;;; emacs-flutter.el --- Flutter Engine sessions in Emacs  -*- lexical-binding: t; -*-

;; Version: 0.1.0
;; Package-Requires: ((emacs "32.0.50"))

(require 'cl-lib)
(require 'json)
(require 'subr-x)
(require 'emacs-flutter-canvas)
(require 'emacs-flutter-input)

(defconst emacs-flutter--max-message 262139)
(defvar emacs-flutter--sessions nil)
(defvar emacs-flutter--reconcile-timer nil)
(defvar-local emacs-flutter--session nil)

(cl-defstruct (emacs-flutter-session (:constructor emacs-flutter--make-session))
  buffer process directory window geometry visible focused ready closed
  methods exit-function pending (incoming (make-hash-table))
  (next-id 0) (generation 0) (sequence 0) (displayed 0))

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

(defun emacs-flutter--answer (session id method params)
  (let* ((methods (emacs-flutter-session-methods session))
         (incoming (emacs-flutter-session-incoming session))
         (handler (alist-get method methods nil nil #'equal))
         (value (cond
                 ((equal method "host/hello")
                  (list :version 1 :capabilities (vconcat (mapcar #'car methods))))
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

(defun emacs-flutter--present (session sequence generation width height)
  (when (emacs-flutter--accept-frame-p session sequence generation width height)
    (let* ((directory (emacs-flutter-session-directory session))
           (file (expand-file-name (format "frame-%d.argb" generation) directory))
           (attributes (file-attributes file))
           (scale (/ 1.0 (nth 2 (emacs-flutter-session-geometry session)))))
      (when (and attributes (= (file-attribute-size attributes) (* width height 4)))
        (emacs-flutter-canvas-present file width height scale)
        (unless (= generation (emacs-flutter-session-displayed session))
          (dolist (old (directory-files directory t "^frame-[0-9]+\\.argb$"))
            (unless (equal old file) (delete-file old))))
        (setf (emacs-flutter-session-sequence session) sequence
              (emacs-flutter-session-displayed session) generation)))))

(defun emacs-flutter--receive-line (session line)
  (cond
   ((equal line "READY 1")
    (setf (emacs-flutter-session-ready session) t)
    (emacs-flutter--send session "FRAME-CREDIT 1")
    (emacs-flutter--queue-reconcile))
   ((string-prefix-p "RPC " line)
    (emacs-flutter--receive-rpc session (substring line 4)))
   ((string-match "\\`FRAME \\([0-9]+\\) \\([0-9]+\\) \\([0-9]+\\) \\([0-9]+\\)\\'" line)
    (let ((frame (mapcar (lambda (group) (string-to-number (match-string group line))) '(1 2 3 4))))
      (unwind-protect
          (apply #'emacs-flutter--present session frame)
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
          (while (string-match "\n" lines start)
            (let ((line (substring lines start (match-beginning 0))))
              (setq start (match-end 0))
              (when (and (not (process-get process 'dropping-line))
                         (<= (string-bytes line) (+ 4 emacs-flutter--max-message)))
                (condition-case err
                    (emacs-flutter--receive-line session line)
                  (error (message "Flutter host: %s" (error-message-string err)))))
              (process-put process 'dropping-line nil)))
          (let ((tail (substring lines start)))
            (when (> (string-bytes tail) (+ 4 emacs-flutter--max-message))
              (process-put process 'dropping-line t))
            (process-put process 'fragment
                         (unless (process-get process 'dropping-line) tail))))))))

(defun emacs-flutter--geometry (window)
  (let ((ratio (frame-scale-factor (window-frame window))))
    (list (round (* ratio (window-body-width window t)))
          (round (* ratio (window-body-height window t))) (float ratio))))

(defun emacs-flutter--reconcile-session (session)
  (let* ((buffer (emacs-flutter-session-buffer session))
         (windows (get-buffer-window-list buffer nil 'visible))
         (window (cond ((memq (selected-window) windows) (selected-window))
                       ((memq (emacs-flutter-session-window session) windows)
                        (emacs-flutter-session-window session))
                       (t (car windows)))))
    (setf (emacs-flutter-session-window session) window)
    (unless (eq (not (null window)) (emacs-flutter-session-visible session))
      (setf (emacs-flutter-session-visible session) (not (null window))
            (emacs-flutter-session-geometry session) nil)
      (emacs-flutter--send session (if window "VISIBLE 1" "VISIBLE 0")))
    (when window
      (let ((geometry (emacs-flutter--geometry window)))
        (unless (or (equal geometry (emacs-flutter-session-geometry session))
                    (<= (car geometry) 0) (<= (cadr geometry) 0))
          (setf (emacs-flutter-session-geometry session) geometry)
          (emacs-flutter--send session (apply #'format "SIZE %d %d %d %.4f"
                                             (cl-incf (emacs-flutter-session-generation session))
                                             geometry)))))
    (let ((focused (and window (eq window (selected-window))
                        (not (eq nil (frame-focus-state (window-frame window)))))))
      (unless (eq focused (emacs-flutter-session-focused session))
        (setf (emacs-flutter-session-focused session) focused)
        (emacs-flutter--send session (if focused "FOCUS 1" "FOCUS 0"))))))

(defun emacs-flutter--reconcile ()
  (setq emacs-flutter--reconcile-timer nil)
  (dolist (session emacs-flutter--sessions)
    (when (and (emacs-flutter-session-ready session) (not (emacs-flutter-session-closed session)))
      (emacs-flutter--reconcile-session session))))

(defun emacs-flutter--queue-reconcile (&rest _)
  (unless emacs-flutter--reconcile-timer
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
    (setq emacs-flutter--sessions (delq session emacs-flutter--sessions))
    (unless emacs-flutter--sessions
      (remove-hook 'window-state-change-functions #'emacs-flutter--queue-reconcile)
      (remove-hook 'window-selection-change-functions #'emacs-flutter--queue-reconcile)
      (remove-function after-focus-change-function #'emacs-flutter--queue-reconcile)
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

(defun emacs-flutter-click-at (session x y)
  "Send a click at logical Canvas coordinates X, Y in SESSION."
  (when (and (emacs-flutter-session-visible session)
             (= (emacs-flutter-session-generation session) (emacs-flutter-session-displayed session)))
    (let ((ratio (nth 2 (emacs-flutter-session-geometry session))))
      (emacs-flutter--send session (format "CLICK %d %d" (round (* x ratio)) (round (* y ratio)))))))

(defun emacs-flutter-send-key (session physical logical &optional character)
  "Send a Flutter key press to SESSION.
PHYSICAL is a USB HID code, LOGICAL a Flutter key ID, and CHARACTER either
nil or a single printable character as a string."
  (unless (or (null character)
              (and (stringp character) (= (length character) 1)
                   (>= (aref character 0) 32)))
    (error "Invalid Flutter key character"))
  (when (emacs-flutter-session-visible session)
    (emacs-flutter--send session (format "KEY %d %d %s" physical logical (or character "")))))

(defun emacs-flutter--pointer-position (event)
  (let* ((position (event-start event))
         (window (posn-window position)))
    (when (and (window-live-p window)
               (eq (window-buffer window) (current-buffer))
               emacs-flutter-canvas--image
               (equal (posn-image position) emacs-flutter-canvas--image))
      (posn-object-x-y position))))

(defun emacs-flutter--mouse-click (event)
  (interactive "e")
  (when-let* ((xy (emacs-flutter--pointer-position event)) (session emacs-flutter--session))
    (emacs-flutter-click-at session (car xy) (cdr xy))))

(defun emacs-flutter--mouse-scroll (event)
  (interactive "e")
  (when-let* ((xy (emacs-flutter--pointer-position event)) (session emacs-flutter--session)
              (ratio (nth 2 (emacs-flutter-session-geometry session))))
    (let ((delta (emacs-flutter--scroll-deltas event)))
      (emacs-flutter--send session (format "SCROLL %d %d %.3f %.3f"
                                         (round (* (car xy) ratio))
                                         (round (* (cdr xy) ratio))
                                         (* (car delta) ratio)
                                         (* (cdr delta) ratio))))))

(defvar-keymap emacs-flutter-mode-map
  :parent emacs-flutter-canvas-mode-map
  "<mouse-1>" #'emacs-flutter--mouse-click
  "<double-mouse-1>" #'emacs-flutter--mouse-click
  "<wheel-up>" #'emacs-flutter--mouse-scroll
  "<wheel-down>" #'emacs-flutter--mouse-scroll
  "<wheel-left>" #'emacs-flutter--mouse-scroll
  "<wheel-right>" #'emacs-flutter--mouse-scroll)

(define-derived-mode emacs-flutter-mode emacs-flutter-canvas-mode "Flutter"
  "Present an application hosted by a Flutter Engine process."
  (add-hook 'kill-buffer-hook #'emacs-flutter--buffer-closed nil t)
  (add-hook 'change-major-mode-hook #'emacs-flutter--buffer-closed nil t)
  (add-hook 'window-size-change-functions #'emacs-flutter--queue-reconcile nil t))

(cl-defun emacs-flutter-open (&key runner assets icu (name "*Flutter*") methods window
                                  display-function exit-function)
  "Open a Flutter app and return its session.
RUNNER, ASSETS and ICU are paths to a matching host, debug asset directory
and ICU data. METHODS is an alist of method names to functions of
(SESSION PARAMS), returning a JSON-compatible value or a deferred action.
DISPLAY-FUNCTION, if supplied, receives the newly created buffer and displays it.
EXIT-FUNCTION, if supplied, receives (SESSION STATUS) after an unexpected host
exit.  It can keep the buffer by returning non-nil."
  (unless (and (file-executable-p runner) (file-readable-p icu)
               (file-readable-p (expand-file-name "kernel_blob.bin" assets)))
    (user-error "A matching Flutter runner, debug bundle and ICU data are required"))
  (let* ((buffer (generate-new-buffer name))
         (directory (make-temp-file "emacs-flutter-" t))
         (session (emacs-flutter--make-session :buffer buffer :directory directory
                                             :methods methods :exit-function exit-function
                                             :pending (make-hash-table))))
    (condition-case err
        (progn
          (with-current-buffer buffer
            (emacs-flutter-mode)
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
          (add-function :after after-focus-change-function #'emacs-flutter--queue-reconcile)
          (cond (display-function (funcall display-function buffer))
                ((window-live-p window) (set-window-buffer window buffer))
                (t (display-buffer buffer)))
          (emacs-flutter--queue-reconcile)
          session)
      (error (emacs-flutter-close session) (signal (car err) (cdr err))))))

(provide 'emacs-flutter)
;;; emacs-flutter.el ends here
