;;; webview-canvas.el --- Host HTML applications in EGFX WebViews -*- lexical-binding: t; -*-

;; SPDX-License-Identifier: GPL-3.0-or-later

(require 'cl-lib)
(require 'egfx)
(require 'json)
(require 'seq)
(require 'subr-x)

(declare-function egfx-browser--native-capabilities "egfx-browser-webview" ())
(declare-function egfx-browser--native-available-p "egfx-browser-webview" ())
(declare-function egfx-browser--native-register-egfx "egfx-browser-webview" (abi))

(defconst webview-canvas--root
  (expand-file-name "../vendor/egfx-browser" (file-name-directory (or load-file-name buffer-file-name))))

(cl-defstruct webview-canvas-session
  buffer presentation-buffer window rows canvas methods pending next-id ready closed height last-visible
  startup-timer on-ready on-visible on-hidden on-focus on-error)

(defun webview-canvas--macos-module-file ()
  "Return the native module with Canvas keyboard support, building it as needed."
  (let* ((source (expand-file-name "native" webview-canvas--root))
         (module (expand-file-name "egfx-browser-webview.dylib" source))
         (keyboard-sources '("egfx_webview_macos.m" "egfx_webview_module.c"
                             "egfx_webview_internal.h")))
    (cond
     ((fboundp 'egfx-browser--native-available-p)
      (unless (and (fboundp 'egfx-browser--native-capabilities)
                   (member "application-shortcuts"
                           (split-string (egfx-browser--native-capabilities) "," t)))
        (user-error "Restart Emacs to load the WebView Canvas keyboard module")))
     ((or (not (file-readable-p module))
          (seq-some (lambda (file) (file-newer-than-file-p (expand-file-name file source) module))
                    keyboard-sources))
      (let ((default-directory source)
            (headers (expand-file-name "native/include" (file-name-directory (locate-library "egfx"))))
            (emacs (expand-file-name invocation-name invocation-directory)))
        (with-current-buffer (get-buffer-create "*WebView Canvas build*")
          (erase-buffer)
          (message "Building WebView Canvas for macOS…")
          (unless (and (eq 0 (process-file "/usr/bin/make" nil (current-buffer) t
                                          (concat "EMACS=" emacs) (concat "EGFX_INCLUDE=" headers)
                                          "egfx-browser-webview.dylib"))
                       (file-readable-p module))
            (user-error "WebView Canvas build failed. See %s" (buffer-name)))))))
    module))

(defun webview-canvas-available-p (&optional frame)
  (and (display-graphic-p frame)
       (egfx-available-p 'native-container frame)
       (plist-get (egfx-load-native-module
                   'egfx-browser :root-dir webview-canvas--root
                   :explicit-file (when (eq system-type 'darwin)
                                    (webview-canvas--macos-module-file))
                   :check-fn (lambda () (fboundp 'egfx-browser--native-available-p))
                   :register-fn #'egfx-browser--native-register-egfx)
                  :registered)
       (egfx-browser--native-available-p)))

(defun webview-canvas-visible-buffer (session)
  (or (webview-canvas-session-presentation-buffer session)
      (webview-canvas-session-buffer session)))

(defun webview-canvas-session-visible (session)
  (let ((window (webview-canvas-session-window session)))
    (and (not (webview-canvas-session-closed session))
         (window-live-p window)
         (eq (window-buffer window) (webview-canvas-visible-buffer session))
         (eq (frame-visible-p (window-frame window)) t))))

(defun webview-canvas--unreserve (session window)
  (when (and (window-live-p window)
             (eq (window-parameter window 'webview-canvas-session) session))
    (set-window-parameter window 'webview-canvas-session nil)
    (set-window-parameter window 'header-line-format nil)
    (with-current-buffer (window-buffer window) (force-mode-line-update))))

(defvar webview-canvas--measuring-minimum nil)

(defun webview-canvas--window-minimum (original &rest args)
  (let ((webview-canvas--measuring-minimum t)) (apply original args)))

(defun webview-canvas--header-minimum (original &optional window)
  (if (and webview-canvas--measuring-minimum
           (let* ((window (or window (selected-window)))
                  (session (window-parameter window 'webview-canvas-session)))
             (and session (eq (window-buffer window) (webview-canvas-visible-buffer session)))))
      0
    (funcall original window)))

(defun webview-canvas-window-line-height (window)
  "Return the native default line height and extra spacing in WINDOW."
  (let* ((frame (window-frame window))
         (height (window-font-height window))
         (spacing (or (buffer-local-value 'line-spacing (window-buffer window))
                      (frame-parameter frame 'line-spacing))))
    (cl-flet ((pixels (value)
                (cond ((integerp value) value)
                      ((floatp value) (round (* value (frame-char-height frame))))
                      (t 0))))
      (max 1 (+ height (if (consp spacing)
                           (+ (pixels (car spacing)) (pixels (cdr spacing)))
                         (pixels spacing)))))))

(defun webview-canvas--geometry (session)
  (let ((visible (webview-canvas-session-visible session)))
    (unless (eq visible (webview-canvas-session-last-visible session))
      (setf (webview-canvas-session-last-visible session) visible)
      (when (webview-canvas-session-ready session)
        (when-let* ((callback (if visible (webview-canvas-session-on-visible session)
                                (webview-canvas-session-on-hidden session))))
          (run-at-time 0 nil (lambda ()
                              (when (and (not (webview-canvas-session-closed session))
                                         (eq visible (webview-canvas-session-visible session)))
                                (funcall callback session)))))))
    (when visible
      (let* ((window (webview-canvas-session-window session))
             (rows (webview-canvas-session-rows session))
             (frame (window-frame window))
             (edges (if rows (window-pixel-edges window) (window-inside-pixel-edges window)))
             (x (nth 0 edges)) (y (nth 1 edges))
             (width (- (nth 2 edges) x (if rows (window-right-divider-width window) 0)))
             (total (- (nth 3 edges) y))
             (height (if rows (- total (min (* rows (webview-canvas-window-line-height window))
                                             (/ total 2))) total)))
        (when (and rows (or (not (eql height (webview-canvas-session-height session)))
                            (not (eq session (window-parameter window 'webview-canvas-session)))))
          (setf (webview-canvas-session-height session) height)
          (set-window-parameter window 'webview-canvas-session session)
          (set-window-parameter window 'header-line-format
                                (list (propertize " " 'display `(space :height (,height)))))
          (with-current-buffer (window-buffer window) (force-mode-line-update)))
        (list :frame frame :window window :buffer (window-buffer window)
              :x x :y y :w width :h height :clip (list x y width height)
              :visible (and (> width 0) (> height 0)))))))

(defun webview-canvas-set-window (session window)
  (unless (eq window (webview-canvas-session-window session))
    (webview-canvas--unreserve session (webview-canvas-session-window session))
    (setf (webview-canvas-session-window session) window
          (webview-canvas-session-height session) nil))
  (webview-canvas--geometry session)
  (when-let* ((canvas (webview-canvas-session-canvas session))) (egfx-refresh canvas)))

(defun webview-canvas-popup-position (session x y)
  "Translate WebView CSS pixel offsets X and Y to an Emacs popup position."
  (let* ((window (webview-canvas-session-window session))
         (outer (window-pixel-edges window))
         (inner (if (webview-canvas-session-rows session) outer (window-inside-pixel-edges window))))
    (list (list (+ (- (nth 0 inner) (nth 0 outer))
                   (min (max 0 (round x)) (max 0 (1- (- (nth 2 inner) (nth 0 inner))))))
                (+ (- (nth 1 inner) (nth 1 outer))
                   (min (max 0 (round y)) (max 0 (1- (- (nth 3 inner) (nth 1 inner)))))))
          window)))

(defun webview-canvas-release-focus (session)
  "Give the keyboard back to Emacs from SESSION's WebView."
  (when-let* ((canvas (webview-canvas-session-canvas session)) ((egfx-live-p canvas)))
    (egfx-native-call canvas 'focus nil)
    (egfx-grab-focus canvas t)))

(defun webview-canvas--json (value)
  (json-serialize value :null-object nil :false-object :false))

(defun webview-canvas--parse (value)
  (json-parse-string value :object-type 'plist :null-object nil :false-object :false))

(defun webview-canvas--javascript (session script callback)
  (let* ((canvas (webview-canvas-session-canvas session))
         (pending (webview-canvas-session-pending session))
         (id (cl-incf (webview-canvas-session-next-id session)))
         (timer (run-at-time 5 nil
                             (lambda ()
                               (when (gethash id pending)
                                 (remhash id pending)
                                 (funcall callback nil "WebView response timed out"))))))
    (puthash id (cons timer callback) pending)
    (unless (condition-case err
                (egfx-native-call canvas 'eval-js id script)
              (error (message "WebView Canvas: %s" (error-message-string err)) nil))
      (remhash id pending)
      (cancel-timer timer)
      (funcall callback nil "WebView request failed"))))

(defun webview-canvas-request (session method params callback)
  (webview-canvas--javascript
   session (format "JSON.stringify(window.webviewCanvas.receive(%s,%s) ?? null)"
                   (webview-canvas--json method) (webview-canvas--json params)) callback))

(defun webview-canvas--reply (session id value error)
  (webview-canvas--javascript
   session (format "window.webviewCanvas.reply(%d,%s,%s)"
                   id (webview-canvas--json value) (webview-canvas--json error)) #'ignore))

(defun webview-canvas--web-message (session json)
  (when (and (stringp json) (<= (string-bytes json) 262144))
    (let* ((packet (ignore-errors (webview-canvas--parse json)))
           (id (and (listp packet) (plist-get packet :id)))
           (method (and (listp packet) (plist-get packet :method))))
      (cond
       ((and (equal method "ready") (not (webview-canvas-session-ready session)))
        (setf (webview-canvas-session-ready session) t)
        (when-let* ((timer (webview-canvas-session-startup-timer session))) (cancel-timer timer))
        (when-let* ((callback (webview-canvas-session-on-ready session)))
          (funcall callback session)))
       ((and (webview-canvas-session-ready session) (integerp id) (> id 0) (stringp method))
        (let ((handler (cdr (assoc method (webview-canvas-session-methods session)))))
          (condition-case err
              (if handler
                  (let ((value (funcall handler session (plist-get packet :params))))
                    (unless (webview-canvas-session-closed session)
                      (webview-canvas--reply session id value nil)))
                (webview-canvas--reply session id nil "Unknown WebView method"))
            (error
             (unless (webview-canvas-session-closed session)
               (webview-canvas--reply session id nil (error-message-string err)))))))))))

(defun webview-canvas--event (session event)
  (unless (webview-canvas-session-closed session)
    (pcase (plist-get event :type)
      ('web-message (webview-canvas--web-message session (plist-get event :message)))
      ('focus-changed
       (when-let* ((handler (webview-canvas-session-on-focus session)))
         (funcall handler session (eq (plist-get event :focused) t))))
      ('js-result
       (let* ((pending (webview-canvas-session-pending session))
              (id (plist-get event :id))
              (entry (gethash id pending)))
         (when entry
           (remhash id pending)
           (cancel-timer (car entry))
           (if (plist-get event :ok)
               (funcall (cdr entry) (ignore-errors (webview-canvas--parse (plist-get event :value))) nil)
             (funcall (cdr entry) nil (plist-get event :value))))))
      ('load-error
       (when-let* ((handler (webview-canvas-session-on-error session)))
         (funcall handler session (plist-get event :message)))))))

(defun webview-canvas-close (session &optional keep-buffer)
  (unless (webview-canvas-session-closed session)
    (setf (webview-canvas-session-closed session) t)
    (when-let* ((timer (webview-canvas-session-startup-timer session))) (cancel-timer timer))
    (webview-canvas--unreserve session (webview-canvas-session-window session))
    (let ((buffer (webview-canvas-session-buffer session))
          (pending (webview-canvas-session-pending session)))
      (maphash (lambda (_ entry) (cancel-timer (car entry))) pending)
      (clrhash pending)
      (egfx-close (webview-canvas-session-canvas session))
      (when (and (not keep-buffer) (buffer-live-p buffer)) (kill-buffer buffer)))))

(cl-defun webview-canvas-open (html &key name window presentation-buffer rows display-function (mode #'special-mode)
                                    methods on-ready on-visible on-hidden on-focus on-error)
  "Mount trusted HTML in WINDOW and return a `webview-canvas-session'."
  (unless (webview-canvas-available-p (window-frame window))
    (user-error "The native EGFX WebView is unavailable"))
  (let* ((buffer (generate-new-buffer (or name "*WebView Canvas*")))
         (session (make-webview-canvas-session
                   :buffer buffer :presentation-buffer presentation-buffer :window window :rows rows
                   :methods methods :on-ready on-ready :on-visible on-visible
                   :on-hidden on-hidden :on-focus on-focus :on-error on-error
                   :pending (make-hash-table :test #'eql) :next-id 0))
         opened)
    (unwind-protect
        (progn
          (with-current-buffer buffer
            (funcall mode)
            (add-hook 'kill-buffer-hook (lambda () (webview-canvas-close session t)) nil t)
            (add-hook 'change-major-mode-hook (lambda () (webview-canvas-close session t)) nil t))
          (if display-function (funcall display-function buffer)
            (set-window-buffer window buffer))
          (when rows
            (unless (advice-member-p #'webview-canvas--window-minimum 'window--min-size-1)
              (advice-add 'window--min-size-1 :around #'webview-canvas--window-minimum)
              (advice-add 'window-header-line-height :around #'webview-canvas--header-minimum)))
          (let ((canvas (egfx-canvas
                         :in (list :buffer (webview-canvas-visible-buffer session)
                                   :rect-fn (lambda () (webview-canvas--geometry session)))
                         :backend 'native-container :native-renderer 'egfx-webview
                         :native-args "ephemeral=1\napplication_shortcuts=1" :multi-window 'active-only
                         :on-native-event (lambda (event)
                                            (run-at-time 0 nil #'webview-canvas--event session event)))))
            (setf (webview-canvas-session-canvas session) canvas)
            (unless (and (eq (plist-get (egfx-canvas-info canvas) :backend) 'native-container)
                         (egfx-native-call canvas 'load-html html "about:blank"))
              (user-error "Could not load the native WebView")))
          (when (and on-ready on-error)
            (setf (webview-canvas-session-startup-timer session)
                  (run-at-time 8 nil
                               (lambda ()
                                 (unless (or (webview-canvas-session-ready session)
                                             (webview-canvas-session-closed session))
                                   (funcall on-error session "WebView startup timed out"))))))
          (setq opened t)
          session)
      (unless opened (webview-canvas-close session)))))

(provide 'webview-canvas)
;;; webview-canvas.el ends here
