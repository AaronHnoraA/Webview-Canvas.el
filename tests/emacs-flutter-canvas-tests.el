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

(ert-deftest emacs-flutter-egfx-reuses-the-retina-canvas-image ()
  (skip-unless (locate-library "egfx"))
  (require 'emacs-flutter-egfx)
  (with-temp-buffer
    (let ((canvas (egfx-canvas :in 'point :columns 1 :rows 1 :backend 'mock)))
      (unwind-protect
          (cl-letf (((symbol-function 'image-flush) (lambda (&rest _) nil)))
            (emacs-flutter-egfx--fit-canvas-image canvas 512 320 0.5)
            (let ((image emacs-flutter-canvas--image))
              (should (eq image (egfx-surface-canvas-spec (egfx-canvas-surface canvas))))
              (should (eq image (overlay-get (egfx-surface-owned-overlay (egfx-canvas-surface canvas)) 'display)))
              (should (= (plist-get (cdr image) :scale) 0.5))
              (emacs-flutter-egfx--fit-canvas-image canvas 512 320 0.5)
              (should (eq image emacs-flutter-canvas--image))
              (emacs-flutter-egfx--fit-canvas-image canvas 800 400 1.0)
              (should-not (eq image emacs-flutter-canvas--image))
              (should (= (plist-get (cdr emacs-flutter-canvas--image) :scale) 1.0))))
        (egfx-close canvas)))))
