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

(require 'emacs-flutter-input)

(ert-deftest emacs-flutter-preserves-subpixel-wheel-deltas ()
  (should (equal (emacs-flutter--scroll-deltas '(wheel-down nil 1 nil (0.25 . -1.75)))
                 '(-0.25 . 1.75)))
  (should (equal (emacs-flutter--scroll-deltas '(wheel-up nil)) '(0 . -48))))

(ert-deftest emacs-flutter-keys-map-to-stable-engine-identities ()
  (should (equal (emacs-flutter--key-description ?a) '(#x70004 97 "a")))
  (should (equal (emacs-flutter--key-description 'left) '(#x70050 #x00100000302)))
  (should-not (emacs-flutter--key-description ?中)))

(ert-deftest emacs-flutter-clipboard-capability-is-opt-in ()
  (let ((kills nil))
    (cl-letf (((symbol-function 'kill-new) (lambda (value) (push value kills))))
      (should (equal "new" (emacs-flutter--write-clipboard nil "new")))
      (should (equal '("new") kills)))))

(ert-deftest emacs-flutter-can-cancel-an-action-before-it-prompts ()
  (let* ((action nil)
         (reply nil)
         (ran nil)
         (session (emacs-flutter--make-session
                   :methods `(("edit" . ,(lambda (_ _) (emacs-flutter-deferred
                                                        (lambda () (setq ran t) "我的输入"))))))))
    (cl-letf (((symbol-function 'run-at-time)
               (lambda (_delay _repeat callback) (setq action callback)))
              ((symbol-function 'emacs-flutter--send-rpc)
               (lambda (_session value) (setq reply value))))
      (emacs-flutter--answer session 1 "edit" nil)
      (should (null ran))
      (emacs-flutter--receive-rpc session "{\"v\":1,\"type\":\"cancel\",\"id\":1}")
      (funcall action)
      (should (null ran))
      (should (null reply))
      (emacs-flutter--answer session 2 "edit" nil)
      (funcall action)
      (should ran)
      (should (equal "我的输入" (plist-get reply :value))))))

(ert-deftest emacs-flutter-app-can-keep-buffer-after-host-exit ()
  (with-temp-buffer
    (let* ((deadline (+ (float-time) 5))
           (status nil)
           (session (emacs-flutter--make-session
                     :buffer (current-buffer)
                     :exit-function (lambda (finished code)
                                      (should (emacs-flutter-session-closed finished))
                                      (setq status code)
                                      t)))
           (process (make-process :name "flutter-failing-test-host"
                                  :command '("/usr/bin/false")
                                  :sentinel #'emacs-flutter--sentinel)))
      (process-put process 'emacs-flutter-session session)
      (setf (emacs-flutter-session-process session) process)
      (while (and (null status) (< (float-time) deadline))
        (accept-process-output process 0.05))
      (should (= status 1))
      (should (buffer-live-p (emacs-flutter-session-buffer session))))))
