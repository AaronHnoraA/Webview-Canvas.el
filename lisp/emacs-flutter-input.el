;;; emacs-flutter-input.el --- Optional editor input capabilities -*- lexical-binding: t; -*-

(require 'cl-lib)

(declare-function emacs-flutter-send-key "emacs-flutter" (session physical logical &optional character modifiers))
(declare-function emacs-flutter-deferred "emacs-flutter" (function))
(defvar emacs-flutter--session)

(defun emacs-flutter--scroll-deltas (event)
  (let ((precise (nth 4 event)))
    (if (and (consp precise) (numberp (car precise)) (numberp (cdr precise)))
        (cons (- (car precise)) (- (cdr precise)))
      (pcase (car event)
        ('wheel-up '(0 . -48))
        ('wheel-down '(0 . 48))
        ('wheel-left '(-48 . 0))
        (_ '(48 . 0))))))

(defconst emacs-flutter--control-keys
  '((return #x70028 #x0010000000d) (tab #x7002b #x00100000009)
    (escape #x70029 #x0010000001b) (backspace #x7002a #x00100000008)
    (delete #x7004c #x0010000007f) (home #x7004a #x00100000306)
    (end #x7004d #x00100000305) (prior #x7004b #x00100000308)
    (next #x7004e #x00100000307) (left #x70050 #x00100000302)
    (right #x7004f #x00100000303) (down #x70051 #x00100000301)
    (up #x70052 #x00100000304) (32 #x7002c 32 " ")))

(defun emacs-flutter--key-description (event)
  (let ((code (and (characterp event) (downcase event))))
    (cond
     ((and code (<= ?a code ?z))
      (list (+ #x70004 (- code ?a)) code (char-to-string event)))
     ((and code (<= ?0 code ?9))
      (list (+ #x7001e (% (+ 9 (- code ?0)) 10)) code (char-to-string event)))
     (t (cdr (assq event emacs-flutter--control-keys))))))

(defun emacs-flutter--forward-key ()
  (interactive)
  (when-let* ((event (pcase last-command-event
                       (13 'return) (9 'tab) ((or 8 127) 'backspace)
                       (_ (pcase (event-basic-type last-command-event)
                            ('backtab 'tab)
                            (key (if (characterp last-command-event) last-command-event key))))))
              (key (emacs-flutter--key-description event))
              (session emacs-flutter--session))
    (let* ((active (cond ((memq last-command-event '(8 9 13 127)) nil)
                         ((eq last-command-event 'backtab) '(shift))
                         (t (event-modifiers last-command-event))))
           (modifiers (cl-loop for (modifier . bit) in '((control . 1) (shift . 2) (meta . 4) (super . 8))
                               when (and (memq modifier active) (not (characterp event)))
                               sum bit)))
      (emacs-flutter-send-key session (car key) (cadr key) (nth 2 key) modifiers))))

(defvar-keymap emacs-flutter-keyboard-mode-map
  "<remap> <self-insert-command>" #'emacs-flutter--forward-key
  "q" #'emacs-flutter--forward-key
  "RET" #'emacs-flutter--forward-key
  "TAB" #'emacs-flutter--forward-key
  "<backtab>" #'emacs-flutter--forward-key
  "DEL" #'emacs-flutter--forward-key
  "<left>" #'emacs-flutter--forward-key
  "<right>" #'emacs-flutter--forward-key
  "<up>" #'emacs-flutter--forward-key
  "<down>" #'emacs-flutter--forward-key
  "<home>" #'emacs-flutter--forward-key
  "<end>" #'emacs-flutter--forward-key
  "<prior>" #'emacs-flutter--forward-key
  "<next>" #'emacs-flutter--forward-key
  "<delete>" #'emacs-flutter--forward-key
  "C-c C-k" #'kill-current-buffer)

(define-minor-mode emacs-flutter-keyboard-mode
  "Forward common Emacs key events to the Flutter view.
Use C-c C-k to close the buffer. Modifier chords keep their Emacs bindings."
  :lighter nil
  :keymap emacs-flutter-keyboard-mode-map)

(defun emacs-flutter--read-clipboard (_session _params)
  (current-kill 0 t))

(defun emacs-flutter--write-clipboard (_session value)
  (unless (stringp value) (user-error "Clipboard text must be a string"))
  (kill-new value)
  value)

(defun emacs-flutter--edit-text (_session params)
  (unless (and (listp params) (stringp (plist-get params :initial)))
    (user-error "Expected a text editing value"))
  (let ((initial (plist-get params :initial)))
    (emacs-flutter-deferred (lambda () (read-string "Flutter input: " initial nil nil t)))))

(defconst emacs-flutter-editor-methods
  '(("clipboard/read" . emacs-flutter--read-clipboard)
    ("clipboard/write" . emacs-flutter--write-clipboard)
    ("editor/read" . emacs-flutter--edit-text))
  "Optional clipboard and native Emacs text methods for a trusted app.")

(provide 'emacs-flutter-input)
;;; emacs-flutter-input.el ends here
