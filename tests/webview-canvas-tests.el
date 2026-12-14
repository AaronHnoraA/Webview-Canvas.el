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
