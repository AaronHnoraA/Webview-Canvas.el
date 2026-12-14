;;; emacs-flutter-egfx.el --- EGFX presentation for Flutter buffers -*- lexical-binding: t; -*-

(require 'egfx)
(require 'emacs-flutter)

(defcustom emacs-flutter-egfx-backend 'auto
  "EGFX backend preference for Flutter buffers.
Auto uses EGFX native GPU presentation with Emacs Canvas as its fallback."
  :type '(choice (const auto) (const emacs-canvas))
  :group 'applications)

(defvar-local emacs-flutter-egfx--canvas nil)
(defvar-local emacs-flutter-egfx--window nil)
(defvar-local emacs-flutter-egfx--shared-pixels nil)

(defun emacs-flutter-egfx-available-p (&optional frame)
  "Return non-nil if EGFX can present Flutter frames on FRAME."
  (and (fboundp 'egfx-present-pixels)
       (or (and (eq emacs-flutter-egfx-backend 'auto)
                (egfx-available-p 'native-gpu frame))
           (egfx-available-p 'emacs-canvas frame))))

(defun emacs-flutter-egfx--close ()
  (when emacs-flutter-egfx--canvas
    (egfx-close emacs-flutter-egfx--canvas)
    (setq emacs-flutter-egfx--canvas nil
          emacs-flutter-egfx--window nil))
  (emacs-flutter-canvas--release))

(defun emacs-flutter-egfx--pointer (session phase event)
  (when-let* (((member "POINTER" (emacs-flutter-session-capabilities session)))
              (button (alist-get (plist-get event :button) '((left . 1) (right . 2) (middle . 4)))))
    (when (equal phase "down")
      (when-let* ((window (emacs-flutter-session-window session))
                  ((window-live-p window)))
        (select-window window)))
    (emacs-flutter--send-pointer
     session phase button (cons (plist-get event :x) (plist-get event :y)))))

(defun emacs-flutter-egfx--wheel (session event)
  (let ((multiplier (if (plist-get event :precise) -1 -48)))
    (emacs-flutter--send-scroll
     session (cons (plist-get event :x) (plist-get event :y))
     (cons (* multiplier (or (plist-get event :dx) 0))
           (* multiplier (or (plist-get event :dy) 0))))))

(defun emacs-flutter-egfx--header-rect (session window)
  "Resolve SESSION's header surface in WINDOW."
  (when (and (window-live-p window)
             (eq (window-buffer window) (emacs-flutter-visible-buffer session)))
    (pcase-let* ((`(,x ,y ,_ ,_) (window-pixel-edges window))
                 (w (emacs-flutter--header-width window))
                 (h (emacs-flutter--header-size session window))
                 (frame (window-frame window)))
      (list :frame frame :window window :buffer (window-buffer window)
            :x x :y y :w w :h h :clip (list x y w h)
            :visible (and (> w 0) (> h 0) (eq (frame-visible-p frame) t))))))

(defun emacs-flutter-egfx--make (session window)
  (let* ((header (emacs-flutter-session-header-rows session))
         (target (if header
                     (list :buffer (emacs-flutter-visible-buffer session)
                           :rect-fn (lambda () (emacs-flutter-egfx--header-rect session window)))
                   window))
         (gpu (and (eq emacs-flutter-egfx-backend 'auto)
                   (egfx-available-p 'native-gpu (window-frame window))))
         (canvas
         (when (or gpu header)
           (egfx-canvas
            :in target :backend (if gpu 'auto 'emacs-canvas) :fallback '(emacs-canvas)
            :native-renderer 'pixels
            :native-args "window-visibility"
            :pacing 'on-demand :key-mode 'emacs
            :on-click (lambda (event)
                        (when (and (eq (plist-get event :button) 'left)
                                   (not (member "POINTER" (emacs-flutter-session-capabilities session))))
                          (emacs-flutter-click-at session (plist-get event :x) (plist-get event :y))))
            :on-pointer-down (lambda (event) (emacs-flutter-egfx--pointer session "down" event))
            :on-pointer-up (lambda (event) (emacs-flutter-egfx--pointer session "up" event))
            :on-drag (lambda (event)
                       (when (eq (plist-get event :type) 'drag-move)
                         (emacs-flutter-egfx--pointer session "move" event)))
            :on-wheel (lambda (event) (emacs-flutter-egfx--wheel session event))
            :on-native-event (lambda (event)
                               (pcase (plist-get event :type)
                                 ('window-visibility
                                  (emacs-flutter--native-window-visibility
                                   session window (plist-get event :visible)))
                                 ('focus-out
                                  (setf (emacs-flutter-session-focused session) nil)
                                  (emacs-flutter--send session "FOCUS 0"))))))))
    (if (and canvas (or header (eq (plist-get (egfx-canvas-info canvas) :backend) 'native-gpu)))
        canvas
      (when canvas (egfx-close canvas))
      (unless (egfx-available-p 'emacs-canvas (window-frame window))
        (user-error "EGFX could not create a GPU surface and has no Emacs Canvas fallback"))
      (let ((inhibit-read-only t))
        (erase-buffer)
        (let ((fallback (egfx-canvas :in 'point :columns 1 :rows 1 :backend 'emacs-canvas
                                     :fallback '(emacs-canvas))))
          (overlay-put (egfx-surface-owned-overlay (egfx-canvas-surface fallback)) 'window window)
          (goto-char (point-min))
          (set-buffer-modified-p nil)
          fallback)))))

(defun emacs-flutter-egfx--fit-canvas-image (canvas width height scale)
  (let ((old-spec (cdr emacs-flutter-canvas--image)))
    ;; Attach the image to EGFX's existing fallback with the correct Retina scale.
    (unless (and (eql width (plist-get old-spec :data-width))
                 (eql height (plist-get old-spec :data-height))
                 (eql scale (plist-get old-spec :scale)))
      (emacs-flutter-canvas--release)
      (setq emacs-flutter-canvas--image
            (list 'image :type 'canvas :id (gensym "flutter-egfx-")
                  :data (make-string (* width height 4) 0)
                  :data-width width :data-height height :scale scale :ascent 'center))
      (let ((surface (egfx-canvas-surface canvas)))
        (setf (egfx-surface-canvas-spec surface) emacs-flutter-canvas--image)
        (if-let* ((overlay (egfx-surface-owned-overlay surface)))
            (overlay-put overlay 'display emacs-flutter-canvas--image)
          (set-window-parameter emacs-flutter-egfx--window 'header-line-format
                                (list (propertize " " 'display emacs-flutter-canvas--image)))
          (with-current-buffer (window-buffer emacs-flutter-egfx--window)
            (force-mode-line-update)))))))

(defun emacs-flutter-egfx-present (session file width height scale &optional shared)
  "Present FILE in SESSION through EGFX at WIDTH, HEIGHT and SCALE.
SHARED means the host will keep the mapped slot stable until acknowledgement."
  (let ((window (emacs-flutter-session-window session)))
    (unless (and (egfx-live-p emacs-flutter-egfx--canvas) (eq window emacs-flutter-egfx--window))
      (emacs-flutter-egfx--close)
      (setq emacs-flutter-egfx--canvas (with-selected-window window (emacs-flutter-egfx--make session window))
            emacs-flutter-egfx--window window
            emacs-flutter-egfx--shared-pixels (eq system-type 'darwin))
      (setf (emacs-flutter-session-presentation session)
            (plist-get (egfx-canvas-info emacs-flutter-egfx--canvas) :backend))
      (add-hook 'kill-buffer-hook #'emacs-flutter-egfx--close nil t)
      (add-hook 'change-major-mode-hook #'emacs-flutter-egfx--close nil t))
    (when (eq (emacs-flutter-session-presentation session) 'emacs-canvas)
      (emacs-flutter-egfx--fit-canvas-image emacs-flutter-egfx--canvas width height scale))
    (let ((format (emacs-flutter-session-pixel-format session)))
      (or (and shared emacs-flutter-egfx--shared-pixels (eq format 'bgra8)
               (eq (emacs-flutter-session-presentation session) 'native-gpu)
               (setq emacs-flutter-egfx--shared-pixels
                     (condition-case nil
                         (egfx-native-call emacs-flutter-egfx--canvas 'present-shared-bgra
                                           file width height)
                       (egfx-error nil))))
          (egfx-present-pixels emacs-flutter-egfx--canvas nil width height
                               :format format :file file)))))

(provide 'emacs-flutter-egfx)
;;; emacs-flutter-egfx.el ends here
