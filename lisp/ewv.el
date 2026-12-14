;;; ewv.el --- Emacs Web Runtime for application buffers -*- lexical-binding: t; -*-

;; SPDX-License-Identifier: GPL-3.0-or-later

(require 'webview-canvas)
(require 'url-parse)

(declare-function ewv-agent--dom-call "ewv-agent" (view origin operation params callback))

(defconst ewv--assets
  (expand-file-name "../assets" (file-name-directory (or load-file-name buffer-file-name))))

(cl-defstruct (ewv-view (:constructor ewv--make-view))
  host origin token url loading failure closed visible focused theme
  (epoch 0) (route-revision 0) (next-id 0)
  (methods (make-hash-table :test #'equal))
  (pending (make-hash-table :test #'eql))
  (exports (make-hash-table :test #'eql))
  (evals (make-hash-table :test #'eql))
  (incoming (make-hash-table :test #'eql))
  (listeners (make-hash-table :test #'equal)))

(defvar-local ewv--view nil)
(defvar-local ewv--private-keymap nil)
(defvar ewv--views nil)
(defvar ewv--bridge-script nil)
(defvar aaron-font-applied-hook)

(define-derived-mode ewv-mode special-mode "Web App"
  "Major mode for a buffer hosting a Web application."
  (keymap-local-set "RET" #'ewv-focus-web))

(defun ewv--origin (url)
  "Return the HTTP(S) origin of URL, or nil for other URLs."
  (when (and (stringp url)
             (string-match-p "\\`https?://" url)
             (not (string-match-p "[[:space:]\\\\]" url)))
    (let* ((uri (url-generic-parse-url url))
           (scheme (url-type uri))
           (host (and (url-host uri) (downcase (url-host uri))))
           (port (url-port uri)))
      (when (and host (or (string-match-p "\\`[a-z0-9.-]+\\'" host)
                          (string-match-p "\\`\\[[a-f0-9:.]+\\]\\'" host))
                 (not (url-user uri)) (not (url-password uri))
                 (integerp port) (< 0 port 65536))
        (concat scheme "://" host (unless (= port (if (equal scheme "https") 443 80))
                                     (format ":%d" port)))))))

(defun ewv--call-native (view operation &rest args)
  (unless (ewv-view-closed view)
    (when-let* ((host (ewv-view-host view))
                (canvas (webview-canvas-session-canvas host)))
      (apply #'egfx-native-call canvas operation args))))

(defun ewv--emit (view event value)
  (dolist (listener (gethash event (ewv-view-listeners view)))
    (condition-case failure
        (funcall listener view value)
      (error (display-warning 'ewv (error-message-string failure))))))

(defun ewv-state (view)
  "Return VIEW's current document and window state as a JSON-compatible plist."
  (list :state (cond ((ewv-view-closed view) "closed")
                     ((ewv-view-failure view) "failed")
                     ((ewv-view-loading view) "loading")
                     (t "ready"))
        :url (ewv-view-url view)
        :generation (ewv-view-epoch view)
        :visible (if (ewv-view-visible view) t :false)
        :focused (if (ewv-view-focused view) t :false)
        :bridge (if (ewv-view-token view) t :false)))

(defun ewv--lifecycle (view event)
  (when (ewv-view-token view)
    (ewv-notify view "view.lifecycle" (append (list :event (symbol-name event)) (ewv-state view)))))

(defun ewv--send (view packet)
  (when-let* ((token (ewv-view-token view)))
    (ewv--call-native
     view 'eval-js
     (format "if (location.origin === %s) window.__ewvReceive?.(%s,%s)"
             (webview-canvas--json (ewv-view-origin view))
             (webview-canvas--json token) (webview-canvas--json packet)))))

(defun ewv--publish-theme (view)
  "Publish the displayed Emacs frame's theme and typography to VIEW."
  (when-let* (((ewv-view-token view))
              (host (ewv-view-host view))
              (window (webview-canvas-session-window host))
              ((window-live-p window)))
    (let* ((frame (window-frame window))
           (height (face-attribute 'default :height frame t))
           (family (face-attribute 'default :family frame t))
           (theme (list :foreground (face-foreground 'default frame t)
                        :background (face-background 'default frame t)
                        :mode (symbol-name (or (frame-parameter frame 'background-mode) 'light))
                        :fontFamily (when (stringp family) family)
                        :fontPoints (when (integerp height) (/ height 10.0))
                        :lineHeight (webview-canvas-window-line-height window))))
      (unless (equal theme (ewv-view-theme view))
        (when (ewv-notify view "theme.changed" theme)
          (setf (ewv-view-theme view) theme))))))

(defun ewv--refresh-themes (&rest _)
  (dolist (view ewv--views) (ewv--publish-theme view)))

(defun ewv--finish (pending id value error)
  (when-let* ((entry (gethash id pending)))
    (remhash id pending)
    (cancel-timer (car entry))
    (condition-case failure
        (funcall (cdr entry) value error)
      (error (display-warning 'ewv (error-message-string failure))))))

(defun ewv--cancel-incoming (view id)
  (let* ((messages (ewv-view-incoming view))
         (entry (gethash id messages)))
    (when entry
      (remhash id messages)
      (setcar entry 'cancelled)
      (ewv--run-cancel-hook (cdr entry)))))

(defun ewv--run-cancel-hook (cancel)
  (when (functionp cancel)
    (condition-case failure
        (funcall cancel)
      (error (display-warning 'ewv (error-message-string failure))))))

(defun ewv--invalidate (view reason)
  (when (ewv-view-token view)
    (ignore-errors (ewv--send view '(:kind "invalidate"))))
  (setf (ewv-view-token view) nil (ewv-view-theme view) nil)
  (cl-incf (ewv-view-epoch view))
  (when-let* ((host (ewv-view-host view)))
    (dolist (id (hash-table-keys (ewv-view-evals view)))
      (condition-case failure
          (webview-canvas-cancel-eval host id reason)
        (error (display-warning 'ewv (error-message-string failure)))))
    (clrhash (ewv-view-evals view)))
  (dolist (pending (list (ewv-view-pending view) (ewv-view-exports view)))
    (dolist (id (hash-table-keys pending))
      (ewv--finish pending id nil reason)))
  (dolist (id (hash-table-keys (ewv-view-incoming view)))
    (ewv--cancel-incoming view id)))

(defun ewv--handle-request (view id method params)
  (let* ((incoming (ewv-view-incoming view))
         (handler (gethash method (ewv-view-methods view)))
         (entry (cons 'pending nil))
         (reply (lambda (value &optional error)
                  (when (eq entry (gethash id incoming))
                    (remhash id incoming)
                    (ewv--send view (list :kind "reply" :id id :value value :error error))))))
    (unless (gethash id incoming)
      (if (>= (hash-table-count incoming) 128)
          (ewv--send view (list :kind "reply" :id id :error "Too many pending Emacs requests"))
        (puthash id entry incoming)
        (if (not handler)
            (funcall reply nil "Unknown Emacs method")
          (condition-case failure
              (let ((cancel (funcall handler view params reply)))
                (cond ((eq entry (gethash id incoming)) (setcdr entry cancel))
                      ((eq (car entry) 'cancelled) (ewv--run-cancel-hook cancel))))
            (error (funcall reply nil (error-message-string failure)))))))))

(defun ewv--message (view json)
  (when (and (ewv-view-token view) (stringp json) (<= (string-bytes json) (* 256 1024)))
    (let ((message (ignore-errors (webview-canvas--parse json))))
      (when (and (listp message) (equal (ewv-view-token view) (plist-get message :ewv)))
        (let ((id (plist-get message :id)))
          (pcase (plist-get message :kind)
            ("resume"
             (when (and (not (ewv-view-loading view)) (not (ewv-view-failure view))
                        (equal (ewv-view-origin view) (ewv--origin (ewv-view-url view))))
               (ewv--invalidate view "WebView document restored")
               (ewv--install-bridge view)))
            ("notify"
             (when (stringp (plist-get message :event))
               (ewv--emit view (plist-get message :event) (plist-get message :payload))))
            ((and (or "request" "reply" "cancel") kind)
             (when (and (integerp id) (> id 0))
               (pcase kind
                 ("request"
                  (when (stringp (plist-get message :method))
                    (ewv--handle-request view id (plist-get message :method) (plist-get message :params))))
                 ("reply" (ewv--finish (ewv-view-pending view) id
                                       (plist-get message :value) (plist-get message :error)))
                 ("cancel" (ewv--cancel-incoming view id)))))))))))

(defun ewv--install-bridge (view)
  (let* ((epoch (ewv-view-epoch view))
         (source (or ewv--bridge-script
                     (setq ewv--bridge-script
                           (with-temp-buffer
                             (insert-file-contents (expand-file-name "ewv-bridge.js" ewv--assets))
                             (buffer-string)))))
         (script (format "JSON.stringify(%s(%s))" source (webview-canvas--json (ewv-view-origin view)))))
    (ewv-eval-js
     view script
     (lambda (token error)
       (when (and (not (ewv-view-closed view)) (= epoch (ewv-view-epoch view)))
         (cond
          (error (ewv--emit view 'error error))
          ((and (stringp token) (string-match-p "\\`[[:xdigit:]]\\{64\\}\\'" token))
           (setf (ewv-view-token view) token)
           (if (ewv--send view (list :kind "ready" :state (ewv-state view)))
               (progn
                 (ewv--publish-theme view)
                 (ewv--emit view 'bridge-ready (ewv-view-url view)))
             (setf (ewv-view-token view) nil)
             (ewv--emit view 'error "Could not activate the WebView bridge")))))))))

(defun ewv--event (view _host event)
  (unless (ewv-view-closed view)
    (ewv--handle-event view event)))

(defun ewv--handle-event (view event)
  (pcase (plist-get event :type)
    ('web-message (ewv--message view (plist-get event :message)))
    ('nav-changed
     (let* ((url (plist-get event :url))
            (old-url (ewv-view-url view))
            (loading (eq t (plist-get event :loading)))
            (new-url (not (equal url old-url)))
            (origin-changed (not (equal (ewv--origin old-url) (ewv--origin url))))
            (was-loading (ewv-view-loading view))
            (was-failed (ewv-view-failure view)))
       (when loading (setf (ewv-view-failure view) nil))
       (when new-url (cl-incf (ewv-view-route-revision view)))
       (setf (ewv-view-url view) url (ewv-view-loading view) loading)
       (when (or (and loading (not was-loading))
                 (and origin-changed (not was-loading) (not was-failed)))
         (ewv--invalidate view "WebView document changed"))
       (let ((epoch (ewv-view-epoch view))
             (origin (ewv--origin url)))
         (when (or new-url (not (eq loading was-loading)))
           (ewv--lifecycle view 'navigation)
           (ewv--emit view 'navigation event))
         (when (and (not loading) (not was-failed) origin (or was-loading origin-changed)
                    (= epoch (ewv-view-epoch view)))
           (ewv--emit view 'ready url)
           (when (and (= epoch (ewv-view-epoch view)) (equal (ewv-view-origin view) origin))
             (ewv--install-bridge view))))))
    ('load-error
     (setf (ewv-view-failure view) t (ewv-view-loading view) nil)
     (ewv--invalidate view "WebView navigation failed")
     (ewv--emit view 'error (plist-get event :message)))
    ('focus-changed
     (let* ((focused (eq t (plist-get event :focused)))
            (type (if focused 'focused 'blurred)))
       (unless (eq focused (ewv-view-focused view))
         (setf (ewv-view-focused view) focused)
         (ewv--lifecycle view type)
         (ewv--emit view type event))))
    ('export-result
     (when (eq (plist-get event :kind) 'screenshot)
       (ewv--finish (ewv-view-exports view) (plist-get event :id)
                    (when (plist-get event :ok) (plist-get event :path))
                    (unless (plist-get event :ok) (plist-get event :error)))))
    ('closed
     (setf (ewv-view-closed view) t (ewv-view-visible view) nil (ewv-view-focused view) nil)
     (setq ewv--views (delq view ewv--views))
     (unless ewv--views
       (remove-hook 'after-load-theme-hook #'ewv--refresh-themes)
       (remove-hook 'after-setting-font-hook #'ewv--refresh-themes)
       (remove-hook 'aaron-font-applied-hook #'ewv--refresh-themes))
     (ewv--invalidate view "WebView closed")
     (ewv--emit view 'closed nil)
     (clrhash (ewv-view-listeners view))
     (clrhash (ewv-view-methods view)))
    ((and (or 'visible 'hidden 'resized) type)
     (pcase type
       ('visible (setf (ewv-view-visible view) t))
       ('hidden (setf (ewv-view-visible view) nil (ewv-view-focused view) nil)))
     (unless (eq type 'hidden) (ewv--publish-theme view))
     (unless (eq type 'resized) (ewv--lifecycle view type))
     (ewv--emit view type event))))

(cl-defun ewv-open (&key name url bridge-origin (storage 'ephemeral) profile-directory
                         (display-function #'display-buffer) on-event)
  "Open application URL in a buffer and return its view.
BRIDGE-ORIGIN explicitly grants the named message bridge to that origin.
ON-EVENT receives (VIEW EVENT VALUE) for lifecycle events."
  (unless (ewv--origin url) (user-error "Web applications require an HTTP(S) URL"))
  (when (and bridge-origin (not (equal bridge-origin (ewv--origin bridge-origin))))
    (user-error "The bridge requires an exact HTTP(S) origin"))
  (let* ((view (ewv--make-view :origin bridge-origin :url url :loading t))
         (host (webview-canvas-open
                nil :url url :name name :storage storage :profile-directory profile-directory
                :display-function display-function :mode #'ewv-mode
                :on-event (lambda (session event) (ewv--event view session event)))))
    (setf (ewv-view-host view) host)
    (with-current-buffer (webview-canvas-session-buffer host)
      (setq-local ewv--view view)
      (add-hook 'text-scale-mode-hook (lambda () (ewv--publish-theme view)) nil t))
    (when on-event
      (dolist (event '(created ready bridge-ready visible hidden resized focused blurred navigation error closed))
        (ewv-subscribe view event (lambda (owner value) (funcall on-event owner event value)))))
    (push view ewv--views)
    (add-hook 'after-load-theme-hook #'ewv--refresh-themes)
    (add-hook 'after-setting-font-hook #'ewv--refresh-themes)
    (add-hook 'aaron-font-applied-hook #'ewv--refresh-themes)
    (ewv--emit view 'created (ewv-buffer view))
    view))

(defun ewv-buffer (view)
  "Return VIEW's application buffer."
  (webview-canvas-session-buffer (ewv-view-host view)))

(defun ewv-current ()
  "Return the application view in the current buffer."
  ewv--view)

(defun ewv-list ()
  "List current application views."
  (copy-sequence ewv--views))

(defun ewv-close (view)
  "Close VIEW and its application buffer."
  (webview-canvas-close (ewv-view-host view)))

(defun ewv-reload (view)
  "Reload VIEW, revoking its current document before starting."
  (ewv--load view 'reload))

(defun ewv-navigate (view url)
  "Navigate VIEW to an HTTP(S) URL."
  (unless (ewv--origin url) (user-error "Web applications require an HTTP(S) URL"))
  (ewv--load view 'load-url url))

(defun ewv--load (view operation &rest args)
  (unless (ewv-view-closed view)
    (setf (ewv-view-loading view) t (ewv-view-failure view) nil)
    (ewv--invalidate view "WebView document changed")
    (or (ignore-errors (apply #'ewv--call-native view operation args))
        (progn
          (ewv--handle-event view '(:type load-error :message "The native WebView rejected the navigation"))
          nil))))

(defun ewv-focus (view target)
  "Give focus to VIEW's WebView or return it to Emacs."
  (pcase target
    ('web (unless (active-minibuffer-window) (ewv--call-native view 'focus t)))
    ('emacs (webview-canvas-release-focus (ewv-view-host view)))
    (_ (user-error "Unknown WebView focus target"))))

(defun ewv-focus-web ()
  "Give the current application the keyboard."
  (interactive)
  (ewv-focus (or (ewv-current) (user-error "No WebView in this buffer")) 'web))

(defun ewv-focus-emacs ()
  "Return the current application's keyboard focus to Emacs."
  (interactive)
  (ewv-focus (or (ewv-current) (user-error "No WebView in this buffer")) 'emacs))

(defun ewv-bind-key (view key command)
  "Bind KEY to COMMAND in VIEW's buffer while Emacs holds the keyboard."
  (with-current-buffer (ewv-buffer view)
    (unless ewv--private-keymap
      (setq-local ewv--private-keymap (copy-keymap (current-local-map)))
      (use-local-map ewv--private-keymap))
    (keymap-set ewv--private-keymap key command)))

(defun ewv-send-key (view key &optional callback)
  "Dispatch a synthetic DOM key KEY to VIEW from Emacs Lisp.
KEY is a DOM KeyboardEvent key string. This is for explicit programmatic use."
  (let ((origin (ewv--origin (ewv-view-url view))))
    (unless (and origin (stringp key) (not (string-empty-p key)))
      (user-error "Programmatic keys require an application page and a DOM key"))
    (require 'ewv-agent)
    (ewv-agent--dom-call view origin 'view.press (list :key key) (or callback #'ignore))))

(defun ewv-subscribe (view event handler)
  "Subscribe HANDLER (VIEW VALUE) to an EVENT, and return an unsubscribe function.
Lifecycle EVENTs are symbols. Named application EVENTs are strings."
  (let ((listeners (ewv-view-listeners view)))
    (push handler (gethash event listeners))
    (lambda () (puthash event (delq handler (gethash event listeners)) listeners))))

(defun ewv-register-method (view method handler)
  "Grant METHOD to VIEW's authorized page.
HANDLER receives (VIEW PARAMS REPLY). Call REPLY with VALUE and optional
ERROR, and optionally return a no-argument function to cancel ongoing work."
  (unless (and (stringp method) (functionp handler))
    (signal 'wrong-type-argument (list '(string function) (list method handler))))
  (puthash method handler (ewv-view-methods view)))

(defun ewv-notify (view event payload)
  "Send a named EVENT with PAYLOAD to VIEW's authorized page."
  (ewv--send view (list :kind "notify" :event event :payload payload)))

(defun ewv-cancel (view id &optional reason)
  "Cancel VIEW's pending request ID."
  (when (gethash id (ewv-view-pending view))
    (ewv--finish (ewv-view-pending view) id nil (or reason "WebView request cancelled"))
    (ewv--send view (list :kind "cancel" :id id))))

(defun ewv-request (view method params callback &optional timeout)
  "Call METHOD in VIEW's authorized page.
Deliver (VALUE ERROR) to CALLBACK and return a cancellable request ID."
  (if (not (ewv-view-token view))
      (progn (funcall callback nil "WebView bridge unavailable") nil)
    (let* ((pending (ewv-view-pending view))
           (id (cl-incf (ewv-view-next-id view)))
           (timer (run-at-time (or timeout 5) nil #'ewv-cancel view id "WebView request timed out")))
      (puthash id (cons timer callback) pending)
      (condition-case failure
          (unless (ewv--send view (list :kind "request" :id id :method method :params params))
            (ewv--finish pending id nil "WebView request failed"))
        (error (ewv--finish pending id nil (error-message-string failure))))
      id)))

(defun ewv-screenshot (view path callback &optional full-page)
  "Save VIEW's native snapshot to local PATH, and call CALLBACK with (PATH ERROR)."
  (setq path (expand-file-name path))
  (when (or (file-remote-p path) (ewv-view-closed view))
    (user-error "Screenshot requires a live view and a local path"))
  (let* ((exports (ewv-view-exports view))
         (id (cl-incf (ewv-view-next-id view)))
         (timer (run-at-time 10 nil #'ewv--finish exports id nil "WebView screenshot timed out")))
    (puthash id (cons timer callback) exports)
    (condition-case failure
        (unless (ewv--call-native view 'screenshot id path full-page)
          (ewv--finish exports id nil "WebView screenshot unavailable"))
      (error (ewv--finish exports id nil (error-message-string failure))))
    id))

(defun ewv-eval-js (view script &optional callback)
  "Evaluate SCRIPT in VIEW from trusted Emacs Lisp and deliver (VALUE ERROR).
With CALLBACK, SCRIPT must return serialized JSON."
  (unless (ewv-view-closed view)
    (if (not callback)
        (ewv--call-native view 'eval-js script)
      (let ((epoch (ewv-view-epoch view))
            (evals (ewv-view-evals view))
            id)
        (setq id
              (webview-canvas--javascript
               (ewv-view-host view) script
               (lambda (value error)
                 (when id (remhash id evals))
                 (if (= epoch (ewv-view-epoch view)) (funcall callback value error)
                   (funcall callback nil (or error "WebView document changed"))))))
        (when id (puthash id t evals))
        id))))

(provide 'ewv)
;;; ewv.el ends here
