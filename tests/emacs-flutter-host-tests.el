;;; emacs-flutter-host-tests.el --- Canvas host tests -*- lexical-binding: t; -*-

(require 'ert)
(require 'emacs-flutter)

(ert-deftest emacs-flutter-protocol-dispatches-only-registered-capabilities ()
  (let* ((calls nil)
         (session (emacs-flutter--make-session
                   :methods `(("echo" . ,(lambda (_ value) value))))))
    (cl-letf (((symbol-function 'emacs-flutter--send-rpc)
               (lambda (_session value) (push value calls))))
      (dolist (method '("echo" "arbitrary"))
        (emacs-flutter--receive-rpc
         session (format "{\"v\":1,\"type\":\"request\",\"id\":1,\"method\":\"%s\",\"params\":42}" method)))
      (should (equal (plist-get (car calls) :code) "method_not_found"))
      (should (= 42 (plist-get (cadr calls) :value))))))

(ert-deftest emacs-flutter-viewport-drops-incorrect-generation-and-pinned-ratio ()
  (let ((session (emacs-flutter--make-session
                  :visible t :generation 4 :geometry '(640 480 2.0) :sequence 9)))
    (should-not (emacs-flutter--accept-frame-p session 10 3 640 480))
    (should-not (emacs-flutter--accept-frame-p session 10 4 320 240))
    (should-not (emacs-flutter--accept-frame-p session 9 4 640 480))
    (should (emacs-flutter--accept-frame-p session 10 4 640 480))
    (setf (emacs-flutter-session-visible session) nil)
    (should-not (emacs-flutter--accept-frame-p session 10 4 640 480))))

(ert-deftest emacs-flutter-close-cancels-pending-requests ()
  (let* ((session (emacs-flutter--make-session :pending (make-hash-table)))
         (closed nil))
    (puthash 1 (cons nil (lambda (_ result) (setq closed result)))
             (emacs-flutter-session-pending session))
    (emacs-flutter-close session)
    (should (equal (plist-get closed :code) "closed"))
    (should (= 0 (hash-table-count (emacs-flutter-session-pending session))))))

(ert-deftest emacs-flutter-buffer-shutdown-does-not-run-kill-hooks-twice ()
  (let ((buffer (generate-new-buffer " *Flutter lifetime test*"))
        (count 0))
    (with-current-buffer buffer
      (emacs-flutter-mode)
      (setq emacs-flutter--session (emacs-flutter--make-session :buffer buffer))
      (add-hook 'kill-buffer-hook (lambda () (cl-incf count)) nil t))
    (kill-buffer buffer)
    (should (= count 1))))

(ert-deftest emacs-flutter-changing-major-mode-releases-the-session ()
  (with-temp-buffer
    (emacs-flutter-mode)
    (let ((session (emacs-flutter--make-session :buffer (current-buffer))))
      (setq emacs-flutter--session session)
      (text-mode)
      (should (buffer-live-p (current-buffer)))
      (should (emacs-flutter-session-closed session)))))
