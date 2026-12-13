;;; emacs-flutter-canvas.el --- Full-window Canvas buffers  -*- lexical-binding: t; -*-

(declare-function evil-local-mode "evil-core" (&optional arg))
(declare-function canvas-refresh "image.c" (image &optional reload-data))
(defvar global-hl-line-mode)
(defvar evil-buffer-regexps)

(defvar-local emacs-flutter-canvas--image nil)

(defvar-keymap emacs-flutter-canvas-mode-map
  :parent special-mode-map
  "<down-mouse-1>" #'ignore
  "<drag-mouse-1>" #'ignore
  "q" #'kill-current-buffer)

(defun emacs-flutter-canvas--disable-editing-ui ()
  "Keep editing controls out of this Canvas buffer."
  ;; Evil can initialize again when a window first displays the buffer.
  (setq-local evil-buffer-regexps '(("\\`" . nil)))
  (when (bound-and-true-p evil-local-mode)
    (evil-local-mode -1))
  (when (bound-and-true-p hl-line-mode)
    (hl-line-mode -1))
  (deactivate-mark t)
  (setq-local cursor-type nil
              cursor-in-non-selected-windows nil
              global-hl-line-mode nil
              display-line-numbers nil))

(defun emacs-flutter-canvas--release ()
  "Evict the mounted image from the redisplay cache."
  (when emacs-flutter-canvas--image
    (image-flush emacs-flutter-canvas--image t)
    (setq emacs-flutter-canvas--image nil)))

;;;###autoload
(define-derived-mode emacs-flutter-canvas-mode special-mode "Flutter Canvas"
  "Display an interactive Canvas without text editing controls."
  (setq-local mode-line-format nil
              header-line-format nil
              tab-line-format nil
              left-fringe-width 0
              right-fringe-width 0
              left-margin-width 0
              right-margin-width 0
              vertical-scroll-bar nil
              horizontal-scroll-bar nil
              buffer-undo-list t
              truncate-lines t)
  (add-hook 'kill-buffer-hook #'emacs-flutter-canvas--release nil t)
  (add-hook 'change-major-mode-hook #'emacs-flutter-canvas--release nil t)
  (add-hook 'after-change-major-mode-hook
            #'emacs-flutter-canvas--disable-editing-ui 90 t))

(provide 'emacs-flutter-canvas)
;;; emacs-flutter-canvas.el ends here
