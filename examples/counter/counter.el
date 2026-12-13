;;; counter.el --- Counter example for the Emacs Flutter host -*- lexical-binding: t; -*-

(defconst emacs-flutter-demo--root (file-name-directory load-file-name))
(let ((load-path (append (list emacs-flutter-demo--root
                               (expand-file-name "../../lisp" emacs-flutter-demo--root))
                         load-path)))
  (require 'emacs-flutter))

(defun emacs-flutter-demo--increment ()
  (interactive)
  (when-let* ((session emacs-flutter--session)
              (window (emacs-flutter-session-window session)))
    (emacs-flutter-click-at session (/ (window-body-width window t) 2) 202)))

;;;###autoload
(defun emacs-flutter-demo ()
  "Open the Flutter Counter in a graphical Emacs window."
  (interactive)
  (unless (and (display-graphic-p) (image-type-available-p 'canvas))
    (user-error "Open the demo in a graphical Emacs with Canvas support"))
  (if-let* ((existing (get-buffer "*Flutter Canvas Counter*")))
      (pop-to-buffer existing)
    (let* ((root emacs-flutter-demo--root)
           (session (emacs-flutter-open
                     :runner (expand-file-name "emacs-flutter-host" root)
                     :assets (expand-file-name "assets" root)
                     :icu (expand-file-name "FlutterEmbedder.framework/Resources/icudtl.dat" root)
                     :name "*Flutter Canvas Counter*"
                     :window (selected-window)
                     :methods '(("demo/echo" . (lambda (_session params) params))))))
      (with-current-buffer (emacs-flutter-session-buffer session)
        (let ((map (make-sparse-keymap)))
          (set-keymap-parent map emacs-flutter-mode-map)
          (define-key map (kbd "SPC") #'emacs-flutter-demo--increment)
          (use-local-map map))))))

(provide 'emacs-flutter-demo)
