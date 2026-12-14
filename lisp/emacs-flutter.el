;;; emacs-flutter.el --- Flutter Engine sessions in Emacs  -*- lexical-binding: t; -*-

;; Version: 0.1.0
;; Package-Requires: ((emacs "32.0.50") (egfx "0.2.1"))

(require 'cl-lib)
(require 'json)
(require 'subr-x)
(require 'face-remap)
(require 'emacs-flutter-canvas)
(require 'emacs-flutter-input)
(require 'emacs-flutter-text)

(declare-function emacs-flutter-egfx-available-p "emacs-flutter-egfx" (&optional frame))
(declare-function emacs-flutter-egfx-present "emacs-flutter-egfx" (session file width height scale &optional shared))
(declare-function emacs-flutter-egfx--close "emacs-flutter-egfx" ())

(defconst emacs-flutter--max-message 262139)
(defcustom emacs-flutter-mapped-frames nil
  "Use shared pixel slots also on compatible software runners.
Metal runners already use shared slots when available."
  :type 'boolean :group 'applications)
(defvar emacs-flutter--sessions nil)
(defvar emacs-flutter--reconcile-timer nil)
(defvar-local emacs-flutter--session nil)
(defvar-local emacs-flutter--occluded-window nil)
(defvar-local emacs-flutter--header-height nil)
(defvar-local emacs-flutter--header-pointer-installed nil)
(defvar emacs-flutter--computing-minimum nil)
(defvar-local emacs-flutter-visibility-change-functions nil
  "Functions called with SESSION and its new visibility in the Flutter buffer.")
(defconst emacs-flutter--frame-visibility-commands
  '(iconify-frame make-frame-invisible make-frame-visible))

(cl-defstruct (emacs-flutter-session (:constructor emacs-flutter--make-session))
  buffer process directory window geometry visible focused ready closed
  methods exit-function presentation capabilities appearance-buffer appearance frame-file
  appearance-subscribed (pixel-format 'bgra8)
  pending (incoming (make-hash-table))
  (next-id 0) (generation 0) (sequence 0) (displayed 0) (presented-frames 0)
  fixed-window header-rows presentation-buffer)

(defun emacs-flutter-visible-buffer (session)
  "Return the buffer displayed by SESSION's window."
  (or (emacs-flutter-session-presentation-buffer session)
      (emacs-flutter-session-buffer session)))

(defun emacs-flutter--send (session message)
  (let ((process (emacs-flutter-session-process session)))
    (when (and (not (emacs-flutter-session-closed session)) (process-live-p process))
      (process-send-string process (concat message "\n"))
      t)))

(defun emacs-flutter--send-rpc (session fields)
  (let ((encoded (json-serialize (append '(:v 1) fields) :null-object nil)))
    (when (> (length encoded) emacs-flutter--max-message)
      (error "Flutter RPC message is too large"))
    (emacs-flutter--send session (concat "RPC " (decode-coding-string encoded 'utf-8)))))

(defun emacs-flutter--error (code message)
  (list :code code :message message))

(defun emacs-flutter--complete (session id value failure)
  (when-let* ((entry (gethash id (emacs-flutter-session-pending session))))
    (remhash id (emacs-flutter-session-pending session))
    (when (car entry) (cancel-timer (car entry)))
    (condition-case err
        (funcall (cdr entry) value failure)
      (error (message "Flutter reply callback: %s" (error-message-string err))))
    t))

(defun emacs-flutter--cancel (session id code)
  (when (gethash id (emacs-flutter-session-pending session))
    (unwind-protect
        (emacs-flutter--send-rpc session (list :type "cancel" :id id))
      (emacs-flutter--complete session id nil
                               (emacs-flutter--error code "Flutter request ended")))))

(defun emacs-flutter-cancel (session id)
  "Cancel the pending request ID in SESSION."
  (emacs-flutter--cancel session id "cancelled"))

(defun emacs-flutter-request (session method params callback &optional timeout)
  "Call METHOD in SESSION with JSON PARAMS.
Call CALLBACK with the result and an error plist, one of which is nil on
completion.  Return a request ID for use with `emacs-flutter-cancel'.
TIMEOUT is in seconds and defaults to five."
  (unless (and (emacs-flutter-session-ready session)
               (not (emacs-flutter-session-closed session)))
    (user-error "Flutter session is not ready"))
  (let ((id (cl-incf (emacs-flutter-session-next-id session))))
    (puthash id (cons (run-at-time (or timeout 5) nil #'emacs-flutter--cancel
                                   session id "timeout")
                      callback)
             (emacs-flutter-session-pending session))
    (condition-case err
        (unless (emacs-flutter--send-rpc session (list :type "request" :id id
                                                        :method method :params params))
          (error "Flutter process has exited"))
      (error (emacs-flutter--complete session id nil
                                      (emacs-flutter--error "transport" (error-message-string err)))))
    id))

(cl-defstruct (emacs-flutter--deferred (:constructor emacs-flutter-deferred (run)))
  run)

(cl-defstruct (emacs-flutter--failure (:constructor emacs-flutter--failure (fields)))
  fields)

(defun emacs-flutter--call-handler (handler session params)
  (condition-case err
      (funcall handler session params)
    (quit (emacs-flutter--failure (emacs-flutter--error "cancelled" "The Emacs action was cancelled")))
    (error (emacs-flutter--failure (emacs-flutter--error "handler_error" (error-message-string err))))))

(defun emacs-flutter--reply (session id value)
  (emacs-flutter--send-rpc
   session
   (if (emacs-flutter--failure-p value)
       (append (list :type "error" :id id) (emacs-flutter--failure-fields value))
     (list :type "result" :id id :value value))))

(defun emacs-flutter--appearance (session)
  "Return SESSION's Emacs typography in logical pixels."
  (let* ((window (emacs-flutter-session-window session))
         (frame (if (window-live-p window) (window-frame window) (selected-frame)))
         (buffer (emacs-flutter-session-appearance-buffer session))
         (effective (if (buffer-live-p buffer) buffer (emacs-flutter-session-buffer session)))
         (family (face-attribute 'default :family frame t))
         (font-window (or (get-buffer-window effective frame) window))
         (font (and (display-graphic-p frame) (face-font 'default frame)))
         (info (and font (font-info font frame)))
         (han-font (when (and font (window-live-p font-window))
                     (with-current-buffer (window-buffer font-window)
                       (font-at 0 font-window "中"))))
         (han-family (when-let* ((value (and han-font (font-get han-font :family))))
                       (format "%s" value)))
         (size (or (and info (> (aref info 2) 0) (aref info 2))
                   (* (face-attribute 'default :height frame t) (/ 96.0 720))))
         (scale (with-current-buffer effective
                  (if (bound-and-true-p text-scale-mode)
                      (expt text-scale-mode-step text-scale-mode-amount)
                    1.0))))
    (list :fontFamily family
          :fontFamilyFallback (if (and han-family (not (equal han-family family)))
                                  (vector han-family)
                                [])
          :fontSize (float size)
          :lineHeight (max 1.0 (/ (float (frame-char-height frame)) size))
          :textScale (float scale))))

(defun emacs-flutter--answer (session id method params)
  (let* ((methods (emacs-flutter-session-methods session))
         (incoming (emacs-flutter-session-incoming session))
         (handler (alist-get method methods nil nil #'equal))
         (value (cond
                 ((equal method "host/hello")
                  (list :version 1 :capabilities (vconcat (mapcar #'car methods) '("host/appearance"))))
                 ((equal method "host/appearance")
                  (setf (emacs-flutter-session-appearance-subscribed session) t
                        (emacs-flutter-session-appearance session) (emacs-flutter--appearance session)))
                 (handler (emacs-flutter--call-handler handler session params))
                 (t (emacs-flutter--failure
                     (emacs-flutter--error "method_not_found" "Unknown Emacs capability"))))))
    (if (emacs-flutter--deferred-p value)
        (when (not (gethash id incoming))
          (puthash id t incoming)
          (run-at-time
           0 nil
           (lambda ()
             (when (and (gethash id incoming)
                        (not (emacs-flutter-session-closed session)))
               (let ((result (emacs-flutter--call-handler
                              (lambda (_session _params) (funcall (emacs-flutter--deferred-run value)))
                              session nil)))
                 (when (gethash id incoming)
                   (remhash id incoming)
                   (emacs-flutter--reply session id result)))))))
      (emacs-flutter--reply session id value))))

(defun emacs-flutter--receive-rpc (session encoded)
  (let ((message (condition-case nil
                     (json-parse-string encoded :object-type 'plist :null-object nil)
                   (json-parse-error nil))))
    (when (and (not (emacs-flutter-session-closed session))
               (listp message) (eql (plist-get message :v) 1)
               (wholenump (plist-get message :id)))
      (let ((id (plist-get message :id)))
        (pcase (plist-get message :type)
          ("request"
           (when (stringp (plist-get message :method))
             (emacs-flutter--answer session id (plist-get message :method) (plist-get message :params))))
          ("cancel" (remhash id (emacs-flutter-session-incoming session)))
          ("result" (emacs-flutter--complete session id (plist-get message :value) nil))
          ("error"
           (emacs-flutter--complete session id nil (emacs-flutter--error
                                                    (plist-get message :code)
                                                    (plist-get message :message)))))))))

(defun emacs-flutter--accept-frame-p (session sequence generation width height)
  (and (not (emacs-flutter-session-closed session))
       (emacs-flutter-session-visible session)
       (= generation (emacs-flutter-session-generation session))
       (> sequence (emacs-flutter-session-sequence session))
       (equal (list width height) (cl-subseq (emacs-flutter-session-geometry session) 0 2))))

(defun emacs-flutter--present (session sequence generation width height &optional slot)
  (when (emacs-flutter--accept-frame-p session sequence generation width height)
    (let* ((directory (emacs-flutter-session-directory session))
           (file (expand-file-name (format "frame-%d%s.argb" generation
                                          (if slot (concat "-" slot) "")) directory))
           (attributes (file-attributes file))
           (scale (/ 1.0 (nth 2 (emacs-flutter-session-geometry session)))))
      (when (and attributes (= (file-attribute-size attributes) (* width height 4))
                 (emacs-flutter-egfx-present session file width height scale slot))
        (unless (= generation (emacs-flutter-session-displayed session))
          (dolist (old (directory-files directory t "^frame-[0-9]+\\(?:-[ab]\\)?\\.argb$"))
            (unless (string-match-p (format "\\`frame-%d\\(?:-[ab]\\)?\\.argb\\'" generation)
                                    (file-name-nondirectory old))
              (delete-file old))))
        (setf (emacs-flutter-session-sequence session) sequence
              (emacs-flutter-session-displayed session) generation
              (emacs-flutter-session-frame-file session) file)
        (cl-incf (emacs-flutter-session-presented-frames session))))))

(defun emacs-flutter--receive-line (session line)
  (cond
   ((string-prefix-p "CAPABILITIES " line)
    (setf (emacs-flutter-session-capabilities session) (split-string (substring line 13))))
   ((equal line "READY 1")
    (setf (emacs-flutter-session-ready session) t)
    (emacs-flutter--send session "FRAME-CREDIT 1")
    (when (and (member "FRAME-MMAP" (emacs-flutter-session-capabilities session))
               (or emacs-flutter-mapped-frames
                   (member "METAL" (emacs-flutter-session-capabilities session))))
      (emacs-flutter--send session "FRAME-MMAP 1"))
    (when (member "RGBA8" (emacs-flutter-session-capabilities session))
      (setf (emacs-flutter-session-pixel-format session) 'rgba8)
      (emacs-flutter--send session "PIXEL-FORMAT RGBA8"))
    (emacs-flutter--queue-reconcile))
   ((string-prefix-p "RPC " line)
    (emacs-flutter--receive-rpc session (substring line 4)))
   ((string-prefix-p "TEXTINPUT " line)
    (emacs-flutter--text-receive (substring line 10)))
   ((string-match "\\`FRAME \\([0-9]+\\) \\([0-9]+\\) \\([0-9]+\\) \\([0-9]+\\)\\(?: \\([ab]\\)\\)?\\'" line)
    (let ((frame (mapcar (lambda (group) (string-to-number (match-string group line))) '(1 2 3 4)))
          (slot (match-string 5 line)))
      (unwind-protect
          (apply #'emacs-flutter--present session (append frame (when slot (list slot))))
        (emacs-flutter--send session (format "FRAME-ACK %d" (car frame))))))))

(defun emacs-flutter--process-filter (process output)
  (when-let* ((session (process-get process 'emacs-flutter-session))
              (buffer (emacs-flutter-session-buffer session))
              ((buffer-live-p buffer)))
    (with-current-buffer buffer
      (when (and (eq emacs-flutter--session session)
                 (not (emacs-flutter-session-closed session)))
        (let ((lines (concat (process-get process 'fragment) output))
              (start 0))
          (while (and (buffer-live-p buffer)
                      (not (emacs-flutter-session-closed session))
                      (eq session (buffer-local-value 'emacs-flutter--session buffer))
                      (string-match "\n" lines start))
            (let ((line (substring lines start (match-beginning 0))))
              (setq start (match-end 0))
              (when (and (not (process-get process 'dropping-line))
                         (<= (string-bytes line) (+ 10 emacs-flutter--max-message)))
                (condition-case err
                    (with-current-buffer buffer
                      (emacs-flutter--receive-line session line))
                  (error (message "Flutter host: %s" (error-message-string err)))))
              (process-put process 'dropping-line nil)))
          (let ((tail (substring lines start)))
            (when (> (string-bytes tail) (+ 10 emacs-flutter--max-message))
              (process-put process 'dropping-line t))
            (process-put process 'fragment
                         (unless (process-get process 'dropping-line) tail))))))))

(defun emacs-flutter--header-size (session window)
  "Space for SESSION's Flutter header above WINDOW's editable rows."
  (let ((height (window-pixel-height window)))
    (max 0 (- height (min (* (emacs-flutter-session-header-rows session)
                              (window-font-height window))
                           (/ height 2))))))

(defun emacs-flutter--set-header (window height)
  "Reserve HEIGHT logical pixels in WINDOW for its Flutter surface."
  (setq emacs-flutter--header-height height)
  (set-window-parameter window 'header-line-format
                        (list (propertize " " 'face 'default
                                         'display `(space :height (,height)))))
  (with-current-buffer (window-buffer window)
    (force-mode-line-update)))

(defun emacs-flutter--header-width (window)
  "Width of WINDOW's Flutter header, leaving its Emacs divider exposed."
  (- (window-pixel-width window)
     (if (window-at-side-p window 'right) 0
       (max 1 (window-right-divider-width window)))))

(defun emacs-flutter--window-minimum (original &rest args)
  (let ((emacs-flutter--computing-minimum t))
    (apply original args)))

(defun emacs-flutter--header-minimum (original &optional window)
  "Exclude the resizable Flutter area from Emacs's minimum window height."
  (if (and emacs-flutter--computing-minimum
           (setq window (or window (selected-window)))
           (window-live-p window)
           (when-let* ((session (window-parameter window 'emacs-flutter-session)))
             (eq (window-buffer window) (emacs-flutter-visible-buffer session))))
      0
    (funcall original window)))

(defun emacs-flutter--geometry (window &optional session)
  (let ((ratio (frame-scale-factor (window-frame window))))
    (if (and session (emacs-flutter-session-header-rows session))
        (let* ((height (emacs-flutter--header-size session window))
               (width (emacs-flutter--header-width window)))
          (with-current-buffer (emacs-flutter-session-buffer session)
            (unless (and (eql height emacs-flutter--header-height)
                         (window-parameter window 'header-line-format))
              (emacs-flutter--set-header window height)))
          (list (round (* ratio width)) (round (* ratio height)) (float ratio)))
      (list (round (* ratio (window-body-width window t)))
            (round (* ratio (window-body-height window t))) (float ratio)))))

(defun emacs-flutter--native-window-visibility (session window visible)
  "Update SESSION's visibility after WINDOW's native visibility changes."
  (when (and (eq window (emacs-flutter-session-window session))
             (buffer-live-p (emacs-flutter-session-buffer session)))
    (with-current-buffer (emacs-flutter-session-buffer session)
      (setq emacs-flutter--occluded-window (unless visible window))
      (emacs-flutter--queue-reconcile))))

(defun emacs-flutter--reconcile-session (session)
  (let* ((buffer (emacs-flutter-session-buffer session))
         (old-window (emacs-flutter-session-window session))
         (presentation (emacs-flutter-visible-buffer session))
         (windows (get-buffer-window-list presentation nil 'visible))
         (fixed (emacs-flutter-session-fixed-window session))
         (window (cond (fixed (and (window-live-p fixed)
                                   (eq (window-buffer fixed) presentation) fixed))
                       ((memq (selected-window) windows) (selected-window))
                       ((memq old-window windows) old-window)
                       ((car windows))
                       ((and (window-live-p old-window)
                             (eq (window-buffer old-window) presentation)) old-window)
                       (t (car (get-buffer-window-list presentation nil t)))))
         (visible (and (memq window windows)
                       (eq (frame-visible-p (window-frame window)) t)
                       (not (eq window (buffer-local-value 'emacs-flutter--occluded-window buffer)))))
         (visibility-changed (not (eq visible (emacs-flutter-session-visible session)))))
    (unless (eq window old-window)
      (with-current-buffer buffer
        (setq emacs-flutter--occluded-window nil
              emacs-flutter--header-height nil)
        (when (and old-window (featurep 'emacs-flutter-egfx))
          (emacs-flutter-egfx--close))))
    (setf (emacs-flutter-session-window session) window)
    (when visibility-changed
      (setf (emacs-flutter-session-visible session) visible
            (emacs-flutter-session-geometry session) nil)
      (cond
       (visible (emacs-flutter--send session "VISIBLE 1"))
       ((member "FRAME-RELEASE" (emacs-flutter-session-capabilities session))
        (emacs-flutter--send session "VISIBLE 0 RELEASE")
        (setf (emacs-flutter-session-frame-file session) nil))
       (t (emacs-flutter--send session "VISIBLE 0"))))
    (when visible
      (let ((geometry (emacs-flutter--geometry window session)))
        (unless (or (and (eq window old-window) (equal geometry (emacs-flutter-session-geometry session)))
                    (<= (car geometry) 0) (<= (cadr geometry) 0))
          (setf (emacs-flutter-session-geometry session) geometry)
          (emacs-flutter--send session (apply #'format "SIZE %d %d %d %.4f"
                                             (cl-incf (emacs-flutter-session-generation session))
                                             geometry))))
      (when (emacs-flutter-session-appearance-subscribed session)
        (let ((appearance (emacs-flutter--appearance session)))
          (unless (equal appearance (emacs-flutter-session-appearance session))
            (setf (emacs-flutter-session-appearance session) appearance)
            (emacs-flutter-request session "host/appearance-changed" appearance #'ignore)))))
    (let ((focused (and visible (eq window (selected-window))
                        (not (eq nil (frame-focus-state (window-frame window)))))))
      (unless (eq focused (emacs-flutter-session-focused session))
        (setf (emacs-flutter-session-focused session) focused)
        (emacs-flutter--send session (if focused "FOCUS 1" "FOCUS 0"))))
    (when visibility-changed
      (with-current-buffer buffer
        (run-hook-with-args 'emacs-flutter-visibility-change-functions session visible)))))

(defun emacs-flutter--reconcile ()
  (setq emacs-flutter--reconcile-timer nil)
  (dolist (session (copy-sequence emacs-flutter--sessions))
    (cond
     ((emacs-flutter-session-closed session)
      (setq emacs-flutter--sessions (delq session emacs-flutter--sessions)))
     ((not (buffer-live-p (emacs-flutter-session-buffer session)))
      (emacs-flutter--close session t))
     ((emacs-flutter-session-ready session)
      (emacs-flutter--reconcile-session session)))))

(defun emacs-flutter--queue-reconcile (&rest _)
  (when (and emacs-flutter--sessions (not emacs-flutter--reconcile-timer))
    (setq emacs-flutter--reconcile-timer (run-at-time 0.02 nil #'emacs-flutter--reconcile))))

(defun emacs-flutter--cleanup-output (session)
  (when-let* ((directory (emacs-flutter-session-directory session)))
    (setf (emacs-flutter-session-directory session) nil)
    (when (file-directory-p directory) (delete-directory directory t))))

(defun emacs-flutter--sentinel (process _event)
  (when-let* (((memq (process-status process) '(exit signal failed)))
              (session (process-get process 'emacs-flutter-session)))
    (emacs-flutter--cleanup-output session)
    (unless (emacs-flutter-session-closed session)
      (let ((callback (emacs-flutter-session-exit-function session))
            (buffer (emacs-flutter-session-buffer session))
            (status (process-exit-status process)))
        (emacs-flutter--close session (functionp callback))
        (when (and callback (buffer-live-p buffer))
          (unless (condition-case err (funcall callback session status)
                    (error (message "Flutter exit callback: %s" (error-message-string err)) nil))
            (kill-buffer buffer)))
        (message "Flutter host exited with status %d" status)))))

(defun emacs-flutter-close (session)
  "Close SESSION and cancel its pending callbacks."
  (emacs-flutter--close session nil))

(defun emacs-flutter--close (session keep-buffer)
  (unless (emacs-flutter-session-closed session)
    (setf (emacs-flutter-session-closed session) t)
    (emacs-flutter--detach-header session (emacs-flutter-session-fixed-window session))
    (setq emacs-flutter--sessions (delq session emacs-flutter--sessions))
    (when (and (emacs-flutter-session-header-rows session)
               (not (seq-some #'emacs-flutter-session-header-rows emacs-flutter--sessions)))
      (advice-remove 'window--min-size-1 #'emacs-flutter--window-minimum)
      (advice-remove 'window-header-line-height #'emacs-flutter--header-minimum))
    (unless emacs-flutter--sessions
      (remove-hook 'window-state-change-functions #'emacs-flutter--queue-reconcile)
      (remove-hook 'window-selection-change-functions #'emacs-flutter--queue-reconcile)
      (remove-hook 'after-setting-font-hook #'emacs-flutter--queue-reconcile)
      (remove-hook 'text-scale-mode-hook #'emacs-flutter--queue-reconcile)
      (remove-function after-focus-change-function #'emacs-flutter--queue-reconcile)
      (dolist (command emacs-flutter--frame-visibility-commands)
        (advice-remove command #'emacs-flutter--queue-reconcile))
      (when emacs-flutter--reconcile-timer
        (cancel-timer emacs-flutter--reconcile-timer)
        (setq emacs-flutter--reconcile-timer nil)))
    (clrhash (emacs-flutter-session-incoming session))
    (when-let* ((pending (emacs-flutter-session-pending session)))
      (dolist (id (hash-table-keys pending))
        (emacs-flutter--complete session id nil
                                 (emacs-flutter--error "closed" "Flutter session closed"))))
    (let ((buffer (emacs-flutter-session-buffer session))
          (process (emacs-flutter-session-process session)))
      (when (buffer-live-p buffer)
        (with-current-buffer buffer
          (emacs-flutter--text-reset)
          (when (featurep 'emacs-flutter-egfx)
            (condition-case err (emacs-flutter-egfx--close)
              (error (message "Flutter presentation cleanup: %s" (error-message-string err)))))))
      (when (and (not keep-buffer) (buffer-live-p buffer)) (kill-buffer buffer))
      (if (process-live-p process)
          (progn
            (ignore-errors (process-send-eof process))
            (run-at-time 0.5 nil
                         (lambda ()
                           (when (process-live-p process) (delete-process process))
                           (emacs-flutter--cleanup-output session))))
        (emacs-flutter--cleanup-output session)))))

(defun emacs-flutter--buffer-closed ()
  (when emacs-flutter--session (emacs-flutter--close emacs-flutter--session t)))

(defun emacs-flutter--detach-header (session window)
  (when (and (window-live-p window)
             (eq session (window-parameter window 'emacs-flutter-session)))
    (set-window-parameter window 'emacs-flutter-session nil)
    (set-window-parameter window 'header-line-format nil)
    (with-current-buffer (window-buffer window)
      (force-mode-line-update))))

(defun emacs-flutter-set-window (session window)
  "Move the fixed SESSION to WINDOW, retaining its Flutter viewport state."
  (let ((previous (emacs-flutter-session-fixed-window session)))
    (unless (eq window previous)
      (emacs-flutter--detach-header session previous)
      (setf (emacs-flutter-session-fixed-window session) window)
      (with-current-buffer (emacs-flutter-session-buffer session)
        (setq emacs-flutter--header-height nil))))
  (when (emacs-flutter-session-header-rows session)
    (unless (advice-member-p #'emacs-flutter--window-minimum 'window--min-size-1)
      (advice-add 'window--min-size-1 :around #'emacs-flutter--window-minimum)
      (advice-add 'window-header-line-height :around #'emacs-flutter--header-minimum))
    (set-window-parameter window 'emacs-flutter-session session))
  (emacs-flutter--queue-reconcile))

(defun emacs-flutter-click-at (session x y)
  "Send a click at logical Canvas coordinates X, Y in SESSION."
  (when (and (emacs-flutter-session-visible session)
             (= (emacs-flutter-session-generation session) (emacs-flutter-session-displayed session)))
    (let ((ratio (nth 2 (emacs-flutter-session-geometry session))))
      (emacs-flutter--send session (format "CLICK %d %d" (round (* x ratio)) (round (* y ratio)))))))

(defun emacs-flutter-send-key (session physical logical &optional character modifiers)
  "Send a Flutter key press to SESSION.
PHYSICAL is a USB HID code, LOGICAL a Flutter key ID, and CHARACTER either
nil or a single printable character as a string.  MODIFIERS is a bit mask
for Control (1), Shift (2), Alt (4), and Command (8)."
  (unless (or (null character)
              (and (stringp character) (= (length character) 1)
                   (>= (aref character 0) 32)))
    (error "Invalid Flutter key character"))
  (when (emacs-flutter-session-visible session)
    (if (and modifiers (> modifiers 0)
             (member "KEY-MOD" (emacs-flutter-session-capabilities session)))
        (emacs-flutter--send session (format "KEY-MOD %d %d %d" modifiers physical logical))
      (emacs-flutter--send session (format "KEY %d %d %s" physical logical (or character ""))))))

(defun emacs-flutter--pointer-position (event &optional end)
  (let* ((position (if end (event-end event) (event-start event)))
         (window (posn-window position)))
    (when-let* (((window-live-p window))
                (session (or (window-parameter window 'emacs-flutter-session)
                             emacs-flutter--session))
                ((eq (window-buffer window) (emacs-flutter-visible-buffer session)))
                (image (buffer-local-value 'emacs-flutter-canvas--image
                                           (emacs-flutter-session-buffer session)))
                ((equal (posn-image position) image)))
      (posn-object-x-y position))))

(defun emacs-flutter--send-pointer (session phase button position)
  (when (and (emacs-flutter-session-visible session)
             (= (emacs-flutter-session-generation session) (emacs-flutter-session-displayed session)))
    (let ((ratio (nth 2 (emacs-flutter-session-geometry session))))
      (emacs-flutter--send session (format "POINTER %s %d %d %d" phase button
                                         (round (* (car position) ratio))
                                         (round (* (cdr position) ratio)))))))

(defun emacs-flutter--mouse-down (event)
  "Track a Flutter pointer press from EVENT until release or cancellation."
  (interactive "e")
  (when-let* ((window (posn-window (event-start event)))
              ((window-live-p window)))
    (with-current-buffer (window-buffer window)
      (when-let* ((session (or (window-parameter window 'emacs-flutter-session)
                               emacs-flutter--session))
                  ((member "POINTER" (emacs-flutter-session-capabilities session)))
                  (type (event-basic-type event))
                  (button (alist-get type '((mouse-1 . 1) (mouse-2 . 4) (mouse-3 . 2))))
                  (position (emacs-flutter--pointer-position event))
                  ((progn
                     (unless (eq window (selected-window))
                       (select-window window)
                       (emacs-flutter--reconcile-session session))
                     (emacs-flutter--send-pointer session "down" button position))))
        (let ((tracking t)
              (generation (emacs-flutter-session-generation session)))
          (unwind-protect
              (track-mouse
                (while tracking
                  (let ((next (read-event)))
                    (cond
                     ((or (emacs-flutter-session-closed session)
                          (/= generation (emacs-flutter-session-generation session)))
                      (setq tracking nil))
                     ((mouse-movement-p next)
                      (when-let* ((new (emacs-flutter--pointer-position next)))
                        (unless (equal position new)
                          (setq position new)
                          (emacs-flutter--send-pointer session "move" button position))))
                     ((eq (event-basic-type next) type)
                      (when-let* ((release (emacs-flutter--pointer-position next t)))
                        (setq position release)
                        (emacs-flutter--send-pointer session "up" button position))
                      (setq tracking nil))
                     ((memq (event-basic-type next) '(wheel-up wheel-down wheel-left wheel-right))
                      (emacs-flutter--mouse-scroll next))
                     (t
                      (push next unread-command-events)
                      (setq tracking nil))))))
            (emacs-flutter--send-pointer session "cancel" button position)))))))

(defun emacs-flutter--mouse-click (event)
  (interactive "e")
  (when-let* ((window (posn-window (event-start event)))
              ((window-live-p window)))
    (with-current-buffer (window-buffer window)
      (when-let* ((xy (emacs-flutter--pointer-position event))
                  (session (or (window-parameter window 'emacs-flutter-session)
                               emacs-flutter--session)))
        (unless (eq window (selected-window))
          (select-window window)
          (emacs-flutter--reconcile-session session))
        (emacs-flutter-click-at session (car xy) (cdr xy))))))

(defun emacs-flutter--send-scroll (session position delta)
  (when (and (emacs-flutter-session-visible session)
             (= (emacs-flutter-session-generation session) (emacs-flutter-session-displayed session)))
    (let ((ratio (nth 2 (emacs-flutter-session-geometry session))))
      (emacs-flutter--send session (format "SCROLL %d %d %.3f %.3f"
                                         (round (* (car position) ratio))
                                         (round (* (cdr position) ratio))
                                         (* (car delta) ratio)
                                         (* (cdr delta) ratio))))))

(defun emacs-flutter--mouse-scroll (event)
  (interactive "e")
  (when-let* ((window (posn-window (event-start event)))
              ((window-live-p window)))
    (with-current-buffer (window-buffer window)
      (when-let* ((session (or (window-parameter window 'emacs-flutter-session)
                               emacs-flutter--session))
                  ((eq window (emacs-flutter-session-window session)))
                  (xy (emacs-flutter--pointer-position event)))
        (emacs-flutter--send-scroll session xy (emacs-flutter--scroll-deltas event))))))

(defvar-keymap emacs-flutter-mode-map
  :parent emacs-flutter-canvas-mode-map
  "<down-mouse-1>" #'emacs-flutter--mouse-down
  "<double-down-mouse-1>" #'emacs-flutter--mouse-down
  "<triple-down-mouse-1>" #'emacs-flutter--mouse-down
  "<down-mouse-2>" #'emacs-flutter--mouse-down
  "<down-mouse-3>" #'emacs-flutter--mouse-down
  "<mouse-1>" #'emacs-flutter--mouse-click
  "<double-mouse-1>" #'emacs-flutter--mouse-click
  "<wheel-up>" #'emacs-flutter--mouse-scroll
  "<wheel-down>" #'emacs-flutter--mouse-scroll
  "<wheel-left>" #'emacs-flutter--mouse-scroll
  "<wheel-right>" #'emacs-flutter--mouse-scroll)

(defvar-keymap emacs-flutter--header-pointer-map
  "<header-line> <down-mouse-1>" #'emacs-flutter--mouse-down
  "<header-line> <double-down-mouse-1>" #'emacs-flutter--mouse-down
  "<header-line> <triple-down-mouse-1>" #'emacs-flutter--mouse-down
  "<header-line> <down-mouse-2>" #'emacs-flutter--mouse-down
  "<header-line> <down-mouse-3>" #'emacs-flutter--mouse-down
  "<header-line> <mouse-1>" #'emacs-flutter--mouse-click
  "<header-line> <wheel-up>" #'emacs-flutter--mouse-scroll
  "<header-line> <wheel-down>" #'emacs-flutter--mouse-scroll
  "<header-line> <wheel-left>" #'emacs-flutter--mouse-scroll
  "<header-line> <wheel-right>" #'emacs-flutter--mouse-scroll)

(define-derived-mode emacs-flutter-mode emacs-flutter-canvas-mode "Flutter"
  "Present an application hosted by a Flutter Engine process.")

(cl-defun emacs-flutter-open (&key runner assets icu (name "*Flutter*") methods window
                                  display-function exit-function appearance-buffer
                                  buffer fixed-window header-rows presentation-buffer)
  "Open a Flutter app and return its session.
RUNNER, ASSETS and ICU are paths to a matching host, compiled asset directory
and ICU data. METHODS is an alist of method names to functions of
(SESSION PARAMS), returning a JSON-compatible value or a deferred action.
DISPLAY-FUNCTION, if supplied, receives the newly created buffer and displays it.
APPEARANCE-BUFFER, if supplied, supplies local text scaling for this app.
BUFFER supplies an initialized presentation buffer whose mode is preserved.
The session owns it until close. FIXED-WINDOW pins the session to WINDOW.
HEADER-ROWS mounts Flutter in the header, reserving rows for native editing.
PRESENTATION-BUFFER can show the header in an existing editable buffer
while this session keeps its own renderer state. Each window can mount
an independent session over the same presentation buffer.
EXIT-FUNCTION, if supplied, receives (SESSION STATUS) after an unexpected host
exit.  It can keep the buffer by returning non-nil.
EGFX presents frames through its GPU backend or Emacs Canvas fallback."
  (unless (and (file-executable-p runner) (file-readable-p icu)
               (or (file-readable-p (expand-file-name "kernel_blob.bin" assets))
                   (file-readable-p (expand-file-name "app_elf_snapshot.so" assets))))
    (user-error "A matching Flutter runner, compiled bundle and ICU data are required"))
  (unless (and (locate-library "egfx") (require 'emacs-flutter-egfx nil t)
               (emacs-flutter-egfx-available-p (and (window-live-p window) (window-frame window))))
    (user-error "Install EGFX with a usable native GPU or Emacs Canvas backend"))
  (setq runner (expand-file-name runner)
        assets (expand-file-name assets)
        icu (expand-file-name icu))
  (let* ((existing-buffer buffer)
         (buffer (or buffer (generate-new-buffer name)))
         (directory (make-temp-file "emacs-flutter-" t))
         (session (emacs-flutter--make-session :buffer buffer :directory directory
                                             :methods methods :exit-function exit-function
                                             :appearance-buffer appearance-buffer
                                             :fixed-window (and fixed-window window)
                                             :header-rows header-rows
                                             :presentation-buffer presentation-buffer
                                             :pending (make-hash-table))))
    (condition-case err
        (progn
          (with-current-buffer buffer
            (unless existing-buffer (emacs-flutter-mode))
            (add-hook 'kill-buffer-hook #'emacs-flutter--buffer-closed nil t)
            (add-hook 'change-major-mode-hook #'emacs-flutter--buffer-closed nil t)
            (add-hook 'window-size-change-functions #'emacs-flutter--queue-reconcile nil t)
            (setq emacs-flutter--session session))
          (let* ((default-directory directory)
                 (process (make-process :name "emacs-flutter" :noquery t :connection-type 'pipe
                                       :coding 'utf-8-unix
                                       :command (list runner assets icu directory)
                                       :filter #'emacs-flutter--process-filter
                                       :sentinel #'emacs-flutter--sentinel)))
            (process-put process 'emacs-flutter-session session)
            (setf (emacs-flutter-session-process session) process))
          (push session emacs-flutter--sessions)
          (add-hook 'window-state-change-functions #'emacs-flutter--queue-reconcile)
          (add-hook 'window-selection-change-functions #'emacs-flutter--queue-reconcile)
          (add-hook 'after-setting-font-hook #'emacs-flutter--queue-reconcile)
          (add-hook 'text-scale-mode-hook #'emacs-flutter--queue-reconcile)
          (add-function :after after-focus-change-function #'emacs-flutter--queue-reconcile)
          (dolist (command emacs-flutter--frame-visibility-commands)
            (unless (advice-member-p #'emacs-flutter--queue-reconcile command)
              (advice-add command :after #'emacs-flutter--queue-reconcile)))
          (cond (display-function (funcall display-function buffer))
                ((window-live-p window) (set-window-buffer window buffer))
                (t (display-buffer buffer)))
          (when (and header-rows (window-live-p window))
            (emacs-flutter-set-window session window)
            (with-current-buffer (emacs-flutter-visible-buffer session)
              (unless emacs-flutter--header-pointer-installed
                (use-local-map (make-composed-keymap emacs-flutter--header-pointer-map
                                                     (current-local-map)))
                (add-hook 'window-size-change-functions #'emacs-flutter--queue-reconcile nil t)
                (setq emacs-flutter--header-pointer-installed t)))
            (emacs-flutter--geometry window session))
          (emacs-flutter--queue-reconcile)
          session)
      (error (emacs-flutter-close session) (signal (car err) (cdr err))))))

(provide 'emacs-flutter)
;;; emacs-flutter.el ends here
