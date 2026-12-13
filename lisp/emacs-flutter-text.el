;;; emacs-flutter-text.el --- Flutter text fields from Emacs input -*- lexical-binding: t; -*-

(require 'json)
(require 'emacs-flutter-input)

(declare-function emacs-flutter--send "emacs-flutter" (session message))

(defvar-local emacs-flutter--text-client nil)
(defvar-local emacs-flutter--text-config nil)
(defvar-local emacs-flutter--text-value nil)

(defun emacs-flutter--text-reset ()
  (setq emacs-flutter--text-client nil
        emacs-flutter--text-config nil
        emacs-flutter--text-value nil)
  (when emacs-flutter-text-input-mode (emacs-flutter-text-input-mode -1)))

(defun emacs-flutter--utf16-offset (text index)
  "Translate a character INDEX in TEXT to a Flutter UTF-16 offset."
  (let ((units 0))
    (dotimes (i index units)
      (cl-incf units (if (> (aref text i) #xffff) 2 1)))))

(defun emacs-flutter--character-index (text offset)
  "Translate a Flutter UTF-16 OFFSET into a character index in TEXT."
  (let ((units 0) (index 0))
    (while (and (< units offset) (< index (length text)))
      (cl-incf units (if (> (aref text index) #xffff) 2 1))
      (cl-incf index))
    index))

(defun emacs-flutter--text-send (method args)
  (when (and emacs-flutter--session emacs-flutter--text-client)
    (let ((json (json-serialize (list :method method :args args))))
      (when (> (string-bytes json) 262133)
        (user-error "Use the native editor for this much text"))
      (emacs-flutter--send emacs-flutter--session
                          (concat "TEXTINPUT " (decode-coding-string json 'utf-8))))))

(defun emacs-flutter--text-receive (encoded)
  (let* ((message (json-parse-string encoded :object-type 'plist :null-object nil :false-object nil))
         (args (plist-get message :args)))
    (pcase (plist-get message :method)
      ("TextInput.setClient"
       (when (and (vectorp args) (= (length args) 2) (integerp (aref args 0)))
         (setq emacs-flutter--text-client (aref args 0)
               emacs-flutter--text-config (aref args 1)
               emacs-flutter--text-value nil)))
      ("TextInput.setEditingState"
       (when (stringp (plist-get args :text))
         (setq emacs-flutter--text-value args)))
      ("TextInput.show"
       (when (and emacs-flutter--text-client (not (plist-get emacs-flutter--text-config :readOnly)))
         (emacs-flutter-text-input-mode 1)))
      ("TextInput.hide" (emacs-flutter-text-input-mode -1))
      ("TextInput.clearClient" (emacs-flutter--text-reset)))))

(defun emacs-flutter--text-selection ()
  "Return the Flutter field's selected character range."
  (let* ((text (or (plist-get emacs-flutter--text-value :text) ""))
         (base (or (plist-get emacs-flutter--text-value :selectionBase) -1))
         (extent (or (plist-get emacs-flutter--text-value :selectionExtent) -1)))
    (cons (if (< (min base extent) 0) (length text)
            (emacs-flutter--character-index text (min base extent)))
          (if (< (min base extent) 0) (length text)
            (emacs-flutter--character-index text (max base extent))))))

(defun emacs-flutter--text-update (text base extent)
  (let ((value (list :text text :selectionBase base :selectionExtent extent
                     :selectionAffinity "TextAffinity.downstream" :selectionIsDirectional :false
                     :composingBase -1 :composingExtent -1)))
    (when (emacs-flutter--text-send "TextInputClient.updateEditingState"
                                   (vector emacs-flutter--text-client value))
      (setq emacs-flutter--text-value value))))

(defun emacs-flutter--text-replace (start end replacement)
  (unless (plist-get emacs-flutter--text-config :readOnly)
    (let* ((text (or (plist-get emacs-flutter--text-value :text) ""))
           (updated (concat (substring text 0 start) replacement (substring text end)))
           (offset (emacs-flutter--utf16-offset updated (+ start (length replacement)))))
      (emacs-flutter--text-update updated offset offset))))

(defun emacs-flutter--text-insert ()
  (interactive)
  (when (characterp last-command-event)
    (pcase-let ((`(,start . ,end) (emacs-flutter--text-selection)))
      (emacs-flutter--text-replace start end (char-to-string last-command-event)))))

(defun emacs-flutter--text-paste ()
  (interactive)
  (pcase-let ((`(,start . ,end) (emacs-flutter--text-selection)))
    (emacs-flutter--text-replace start end (current-kill 0 t))))

(defun emacs-flutter--text-copy ()
  (interactive)
  (pcase-let ((`(,start . ,end) (emacs-flutter--text-selection)))
    (when (and (< start end) (not (plist-get emacs-flutter--text-config :obscureText)))
      (kill-new (substring (plist-get emacs-flutter--text-value :text) start end)))))

(defun emacs-flutter--text-cut ()
  (interactive)
  (unless (plist-get emacs-flutter--text-config :obscureText)
    (emacs-flutter--text-copy)
    (pcase-let ((`(,start . ,end) (emacs-flutter--text-selection)))
      (when (< start end) (emacs-flutter--text-replace start end "")))))

(defun emacs-flutter--text-select-all ()
  (interactive)
  (let ((text (or (plist-get emacs-flutter--text-value :text) "")))
    (emacs-flutter--text-update text 0 (emacs-flutter--utf16-offset text (length text)))))

(defun emacs-flutter--text-step (text index forward)
  (if forward
      (+ index (length (car (string-glyph-split (substring text index)))))
    (- index (length (car (last (string-glyph-split (substring text 0 index))))))))

(defun emacs-flutter--text-delete ()
  (interactive)
  (let ((text (or (plist-get emacs-flutter--text-value :text) ""))
        (forward (eq (event-basic-type last-command-event) 'delete)))
    (pcase-let ((`(,start . ,end) (emacs-flutter--text-selection)))
      (when (= start end)
        (if forward
            (setq end (emacs-flutter--text-step text end t))
          (setq start (emacs-flutter--text-step text start nil))))
      (when (< start end) (emacs-flutter--text-replace start end "")))))

(defun emacs-flutter--text-move ()
  (interactive)
  (let* ((text (or (plist-get emacs-flutter--text-value :text) ""))
         (key (event-basic-type last-command-event))
         (extend (memq 'shift (event-modifiers last-command-event)))
         (end-offset (or (plist-get emacs-flutter--text-value :selectionExtent) -1))
         (extent (if (< end-offset 0) (length text) (emacs-flutter--character-index text end-offset)))
         (base-offset (or (plist-get emacs-flutter--text-value :selectionBase) -1))
         (line-start (1+ (or (cl-position ?\n text :end extent :from-end t) -1)))
         (line-end (or (string-search "\n" text extent) (length text)))
         (destination
          (pcase key
            ('home line-start)
            ('end line-end)
            ('left (emacs-flutter--text-step text extent nil))
            ('right (emacs-flutter--text-step text extent t))
            ('up (if (zerop line-start) 0
                   (let* ((previous-end (1- line-start))
                          (previous-start (1+ (or (cl-position ?\n text :end previous-end :from-end t) -1))))
                     (min previous-end (+ previous-start (- extent line-start))))))
            ('down (if (= line-end (length text)) line-end
                     (let* ((next-start (1+ line-end))
                            (next-end (or (string-search "\n" text next-start) (length text))))
                       (min next-end (+ next-start (- extent line-start)))))))))
    (unless extend
      (pcase-let ((`(,start . ,end) (emacs-flutter--text-selection)))
        (when (< start end)
          (pcase key ('left (setq destination start)) ('right (setq destination end))))))
    (let ((offset (emacs-flutter--utf16-offset text destination)))
      (emacs-flutter--text-update text
                                  (if extend (if (< base-offset 0)
                                                 (emacs-flutter--utf16-offset text extent)
                                               base-offset)
                                    offset)
                                  offset))))

(defun emacs-flutter--text-enter ()
  (interactive)
  (let ((action (or (plist-get emacs-flutter--text-config :inputAction) "TextInputAction.done")))
    (if (equal action "TextInputAction.newline")
        (let ((last-command-event ?\n)) (emacs-flutter--text-insert))
      (emacs-flutter--text-send "TextInputClient.performAction"
                               (vector emacs-flutter--text-client action)))))

(defun emacs-flutter--text-read-native ()
  "Edit the entire field in the Emacs minibuffer with its active input method."
  (interactive)
  (when (plist-get emacs-flutter--text-config :obscureText)
    (user-error "Use the focused Flutter password field for this input"))
  (let* ((client emacs-flutter--text-client)
         (text (or (plist-get emacs-flutter--text-value :text) ""))
         (updated (read-string "Flutter input: " text nil nil t)))
    (when (and (eql emacs-flutter--text-client client)
               (equal text (or (plist-get emacs-flutter--text-value :text) "")))
      (emacs-flutter--text-replace 0 (length text) updated))))

(defvar emacs-flutter-text-input-mode-map
  (let ((map (make-sparse-keymap)))
    (define-key map [remap self-insert-command] #'emacs-flutter--text-insert)
    (cl-loop for character from 32 to 126
             do (define-key map (vector character) #'emacs-flutter--text-insert))
    (dolist (binding '("TAB" "<backtab>" "<prior>" "<next>" "<escape>"))
      (define-key map (kbd binding) #'emacs-flutter--forward-key))
    (dolist (binding '("DEL" "<backspace>" "<delete>"))
      (define-key map (kbd binding) #'emacs-flutter--text-delete))
    (dolist (binding '("<left>" "<right>" "<up>" "<down>" "<home>" "<end>"
                       "S-<left>" "S-<right>" "S-<up>" "S-<down>" "S-<home>" "S-<end>"))
      (define-key map (kbd binding) #'emacs-flutter--text-move))
    (define-key map (kbd "RET") #'emacs-flutter--text-enter)
    (define-key map (kbd "C-y") #'emacs-flutter--text-paste)
    (define-key map (kbd "s-v") #'emacs-flutter--text-paste)
    (define-key map (kbd "M-w") #'emacs-flutter--text-copy)
    (define-key map (kbd "s-c") #'emacs-flutter--text-copy)
    (define-key map (kbd "s-x") #'emacs-flutter--text-cut)
    (define-key map (kbd "s-a") #'emacs-flutter--text-select-all)
    (define-key map (kbd "C-c C-e") #'emacs-flutter--text-read-native)
    map))

(define-minor-mode emacs-flutter-text-input-mode
  "Send committed text and basic editing input to the focused Flutter field."
  :lighter nil :keymap emacs-flutter-text-input-mode-map)

(provide 'emacs-flutter-text)
;;; emacs-flutter-text.el ends here
