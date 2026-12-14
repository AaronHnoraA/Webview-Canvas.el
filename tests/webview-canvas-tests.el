;;; webview-canvas-tests.el --- WebView bridge tests -*- lexical-binding: t; -*-

(require 'ert)
(require 'webview-canvas)

(ert-deftest webview-canvas-registers-forked-native-provider ()
  (let ((result (egfx-load-native-module
                 'egfx-browser :root-dir webview-canvas--root
                 :check-fn (lambda () (fboundp 'egfx-browser--native-available-p))
                 :register-fn #'egfx-browser--native-register-egfx)))
    (should (plist-get result :registered))
    (should (string-prefix-p webview-canvas--root (plist-get result :path)))))

(ert-deftest webview-canvas-rejects-a-loaded-stock-provider-on-macos ()
  (cl-letf (((symbol-function 'egfx-browser--native-available-p) (lambda () t))
            ((symbol-function 'egfx-browser--native-capabilities) (lambda () "web-message")))
    (should-error (webview-canvas--macos-module-file) :type 'user-error)))

(ert-deftest webview-canvas-dispatches-only-registered-page-messages ()
  (let* (replies value
         (session (make-webview-canvas-session
                   :methods (list (cons "ok" (lambda (_ params) (setq value params)))))))
    (cl-letf (((symbol-function 'webview-canvas--reply)
               (lambda (_ id body error) (push (list id body error) replies))))
      (webview-canvas--web-message session "{\"id\":1,\"method\":\"ok\",\"params\":0}")
      (should-not value)
      (webview-canvas--web-message session "{\"method\":\"ready\"}")
      (webview-canvas--web-message session "{\"id\":2,\"method\":\"ok\",\"params\":42}")
      (webview-canvas--web-message session "{\"id\":3,\"method\":\"eval\"}")
      (should (equal replies '((3 nil "Unknown WebView method") (2 42 nil)))))))

(ert-deftest webview-canvas-clears-pending-native-callbacks-on-close ()
  (let* ((pending (make-hash-table))
         (session (make-webview-canvas-session :pending pending))
         (timer (run-at-time 60 nil #'ignore)))
    (unwind-protect
        (progn
          (puthash 1 (cons timer #'ignore) pending)
          (webview-canvas-close session)
          (should (webview-canvas-session-closed session))
          (should (= 0 (hash-table-count pending)))
          (should-not (memq timer timer-list)))
      (cancel-timer timer))))

(ert-deftest webview-canvas-reports-native-focus-to-the-owning-session ()
  (let* (events
         (session (make-webview-canvas-session
                   :on-focus (lambda (owner focused) (push (cons owner focused) events)))))
    (webview-canvas--event session '(:type focus-changed :focused t))
    (webview-canvas--event session '(:type focus-changed :focused nil))
    (setf (webview-canvas-session-closed session) t)
    (webview-canvas--event session '(:type focus-changed :focused t))
    (should (equal events (list (cons session nil) (cons session t))))))

(ert-deftest webview-canvas-batches-events-in-order-and-yields-under-load ()
  (let* ((pending (make-hash-table :test #'eql))
         (received nil)
         (session (make-webview-canvas-session
                   :pending pending
                   :on-event (lambda (_ event)
                               (push (plist-get event :type) received)
                               (when (eq (plist-get event :type) 'web-message)
                                 (error "Observer failed")))))
         (scheduled nil)
         (webview-canvas--event-batch-limit 2)
         (webview-canvas--event-batch-seconds 60)
         result)
    (puthash 1 (cons (timer-create) (lambda (value error) (setq result (list value error)))) pending)
    (cl-letf (((symbol-function 'display-warning) #'ignore)
              ((symbol-function 'run-at-time)
               (lambda (delay _interval function &rest args)
                 (push (list delay function args) scheduled)
                 (timer-create))))
      (webview-canvas--enqueue-event session '(:type nav-changed :loading t))
      (webview-canvas--enqueue-event session '(:type web-message :message "{}"))
      (webview-canvas--enqueue-event session '(:type js-result :id 1 :ok t :value "42"))
      (should (= (length scheduled) 1))
      (pcase-let ((`(0 ,function ,args) (pop scheduled)))
        (apply function args))
      (should (equal received '(web-message nav-changed)))
      (should-not result)
      (pcase-let ((`(,delay ,function ,args) (pop scheduled)))
        (should (> delay 0))
        (apply function args))
      (should (equal received '(js-result web-message nav-changed)))
      (should (equal result '(42 nil)))
      (should-not scheduled))))

(ert-deftest webview-canvas-merges-adjacent-resizes-and-clears-events-on-close ()
  (let* ((received nil)
         (session (make-webview-canvas-session
                   :pending (make-hash-table)
                   :on-event (lambda (_ event) (push event received))))
         scheduled)
    (cl-letf (((symbol-function 'run-at-time)
               (lambda (_delay _interval function &rest args)
                 (push (cons function args) scheduled)
                 (timer-create))))
      (webview-canvas--enqueue-event session '(:type resized :width 80))
      (webview-canvas--enqueue-event session '(:type resized :width 160))
      (webview-canvas--enqueue-event session '(:type focus-changed :focused t))
      (webview-canvas--enqueue-event session '(:type resized :width 240))
      (should (= (length scheduled) 1))
      (let ((work (pop scheduled))) (apply (car work) (cdr work)))
      (should (equal (mapcar (lambda (event) (plist-get event :width)) received) '(240 nil 160)))
      (webview-canvas--enqueue-event session '(:type resized :width 320))
      (webview-canvas-close session)
      (let ((work (pop scheduled))) (apply (car work) (cdr work)))
      (should (equal (mapcar (lambda (event) (plist-get event :width)) received)
                     '(nil 240 nil 160))))))

(ert-deftest webview-canvas-replies-without-tracking-an-unused-result ()
  (let ((session (make-webview-canvas-session :canvas 'canvas :pending (make-hash-table) :next-id 0))
        calls)
    (cl-letf (((symbol-function 'egfx-native-call) (lambda (&rest args) (push args calls) t))
              ((symbol-function 'run-at-time) (lambda (&rest _) (ert-fail "Reply allocated a result timer"))))
      (webview-canvas--reply session 3 "ok" nil)
      (should (equal calls '((canvas eval-js "window.webviewCanvas.reply(3,\"ok\",null)"))))
      (should (zerop (hash-table-count (webview-canvas-session-pending session)))))))

(ert-deftest webview-canvas-loads-an-app-url-in-a-side-window ()
  (let (arguments calls closed session)
    (save-window-excursion
      (cl-letf (((symbol-function 'webview-canvas-available-p) (lambda (&optional _) t))
                ((symbol-function 'egfx-canvas) (lambda (&rest args) (setq arguments args) 'canvas))
                ((symbol-function 'egfx-canvas-info) (lambda (_) '(:backend native-container)))
                ((symbol-function 'egfx-native-call) (lambda (&rest args) (push args calls) t))
                ((symbol-function 'egfx-close) (lambda (canvas) (setq closed canvas))))
        (setq session (webview-canvas-open
                       nil :url "http://127.0.0.1:8080/app"
                       :display-function (lambda (buffer)
                                           (display-buffer-in-side-window buffer '((side . right))))))
        (unwind-protect
            (progn
              (should (equal (plist-get arguments :native-args)
                             "ephemeral=1\napplication_shortcuts=1"))
              (should (equal calls '((canvas load-url "http://127.0.0.1:8080/app"))))
              (should (eq (window-buffer (webview-canvas-session-window session))
                          (webview-canvas-session-buffer session))))
          (kill-buffer (webview-canvas-session-buffer session)))
        (should (eq closed 'canvas))))))

(ert-deftest webview-canvas-checks-native-storage-arguments ()
  (should (equal (webview-canvas--storage-args 'ephemeral nil) "ephemeral=1"))
  (should-error (webview-canvas--storage-args 'persistent nil) :type 'user-error)
  (should-error (webview-canvas--storage-args 'persistent "/tmp/profile\nephemeral=1")
                :type 'user-error)
  (should (equal (webview-canvas--storage-args 'persistent "/tmp/app-data")
                 "profile=/tmp/app-data\nephemeral=0")))

(ert-deftest webview-canvas-rejects-legacy-message-handlers-for-url-pages ()
  (should-error (webview-canvas-open nil :url "https://example.test/"
                                    :methods '(("unsafe" . ignore)))
                :type 'user-error))

(ert-deftest webview-canvas-follows-the-selected-window-of-an-app ()
  (save-window-excursion
    (with-temp-buffer
      (let* ((left (selected-window))
             (right (split-window-right))
             (session (make-webview-canvas-session
                       :buffer (current-buffer) :window left :follow-window t)))
        (set-window-buffer left (current-buffer))
        (set-window-buffer right (current-buffer))
        (select-window right)
        (cl-letf (((symbol-function 'display-graphic-p) (lambda (&optional _) t)))
          (should (eq (plist-get (webview-canvas--geometry session) :window) right)))
        (should (eq (webview-canvas-session-window session) right))))))

(ert-deftest webview-canvas-restores-the-window-after-a-failed-mount ()
  (save-window-excursion
    (let ((windows (window-list))
          (previous-buffer (window-buffer)))
      (cl-letf (((symbol-function 'webview-canvas-available-p) (lambda (&optional _) nil)))
        (should-error
         (webview-canvas-open nil :name " *Unavailable app*" :url "http://127.0.0.1:8080/"
                              :display-function (lambda (buffer)
                                                  (set-window-buffer (split-window-right) buffer)))
         :type 'user-error))
      (should (equal (window-list) windows))
      (should (eq (window-buffer) previous-buffer))
      (should-not (get-buffer " *Unavailable app*")))))
