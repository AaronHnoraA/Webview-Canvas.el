;;; emacs-flutter-canvas-tests.el --- Canvas buffer regressions  -*- lexical-binding: t; -*-

(require 'ert)
(require 'emacs-flutter-canvas)

(ert-deftest emacs-flutter-canvas-does-not-restore-an-evil-cursor ()
  (skip-unless (require 'evil nil t))
  (let ((previous evil-mode))
    (unwind-protect
        (progn
          (evil-mode 1)
          (with-temp-buffer
            (emacs-flutter-canvas-mode)
            (evil-initialize)
            (evil-refresh-cursor)
            (should-not evil-local-mode)
            (should-not cursor-type)
            (should-not cursor-in-non-selected-windows))
          (with-temp-buffer
            (text-mode)
            (should evil-local-mode)))
      (evil-mode (if previous 1 -1)))))

(ert-deftest emacs-flutter-canvas-mounts-the-exact-image-it-refreshes ()
  (let ((file (make-temp-file "flutter-canvas-test-" nil nil "12345678")))
    (unwind-protect
        (with-temp-buffer
          (emacs-flutter-canvas-mode)
          (emacs-flutter-canvas-present file 2 1)
          (let ((image (get-text-property (point-min) 'display)))
            (should (eq image emacs-flutter-canvas--image))
            (emacs-flutter-canvas-present file 2 1)
            (should (eq image emacs-flutter-canvas--image))
            (emacs-flutter-canvas-present file 1 2)
            (should-not (eq image emacs-flutter-canvas--image))
            (should (eq emacs-flutter-canvas--image
                        (get-text-property (point-min) 'display)))))
      (delete-file file))))
