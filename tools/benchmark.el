;;; benchmark.el --- Measure visible and idle Flutter presentations -*- lexical-binding: t; -*-

(require 'cl-lib)
(require 'json)

(defun emacs-flutter-benchmark--child-cpu (process)
  (with-temp-buffer
    (unless (zerop (call-process "/bin/ps" nil t nil "-p"
                                 (number-to-string (process-id process)) "-o" "time="))
      (error "Flutter host exited during the benchmark"))
    (cl-reduce (lambda (seconds part) (+ (* seconds 60) (string-to-number part)))
               (split-string (string-trim (buffer-string)) ":") :initial-value 0.0)))

(defun emacs-flutter-benchmark--wait (predicate stage)
  (let ((deadline (+ (float-time) 8)))
    (while (and (not (funcall predicate)) (< (float-time) deadline))
      (accept-process-output nil 0.025)
      (redisplay))
    (unless (funcall predicate) (error "Flutter benchmark timed out in %s" stage))))

(defun emacs-flutter-benchmark--animate (session animate)
  (let (done failure)
    (emacs-flutter-request session "counter/animate" (if animate t :false)
                           (lambda (_ error) (setq done t failure error)))
    (emacs-flutter-benchmark--wait (lambda () done) "animation RPC")
    (when failure (error "Counter animation failed: %S" failure))))

(defun emacs-flutter-benchmark--sample (session label duration)
  (let ((settled (+ (float-time) 0.65)))
    (while (< (float-time) settled)
      (accept-process-output nil 0.025)
      (redisplay)))
  (let* ((process (emacs-flutter-session-process session))
         (old-child-cpu (emacs-flutter-benchmark--child-cpu process))
         (old-cpu (get-internal-run-time))
         (start (float-time))
         (frames (emacs-flutter-session-presented-frames session))
         (sequence (emacs-flutter-session-sequence session)))
    (while (< (- (float-time) start) duration)
      (accept-process-output nil 0.025)
      (redisplay))
    (let* ((elapsed (- (float-time) start))
           (emacs-cpu (float-time (time-subtract (get-internal-run-time) old-cpu)))
           (engine-cpu (- (emacs-flutter-benchmark--child-cpu process) old-child-cpu))
           (accepted (- (emacs-flutter-session-presented-frames session) frames)))
      (list :phase label :seconds elapsed :frames accepted
            :acceptedFps (/ accepted elapsed)
            :discarded (max 0 (- (emacs-flutter-session-sequence session) sequence accepted))
            :emacsCpuSeconds emacs-cpu :hostCpuSeconds engine-cpu))))

(defun emacs-flutter-benchmark--backend (bundle requested seconds)
  (let* ((emacs-flutter-egfx-backend requested)
         (window (selected-window))
         (original (window-buffer window))
         (start (float-time))
         (session (emacs-flutter-open
                   :name "*Flutter Canvas Benchmark*" :window window
                   :runner (expand-file-name "emacs-flutter-host" bundle)
                   :icu (expand-file-name "FlutterEmbedder.framework/Resources/icudtl.dat" bundle)
                   :assets (expand-file-name "assets" bundle)
                   :methods '(("demo/echo" . (lambda (_session value) value))))))
    (unwind-protect
        (progn
          (emacs-flutter-benchmark--wait (lambda () (> (emacs-flutter-session-presented-frames session) 0))
                                        "first frame")
          (let* ((startup (- (float-time) start))
                 (geometry (emacs-flutter-session-geometry session))
                 (idle (emacs-flutter-benchmark--sample session "visible-idle" seconds)))
            (emacs-flutter-benchmark--animate session t)
            (let ((active (emacs-flutter-benchmark--sample session "visible-animation" seconds)))
              (set-window-buffer window original)
              (emacs-flutter--reconcile)
              (emacs-flutter-benchmark--wait (lambda () (not (emacs-flutter-session-visible session)))
                                            "hide")
              (list :backend (symbol-name (emacs-flutter-session-presentation session))
                    :geometry (vconcat geometry) :firstFrameSeconds startup
                    :samples (vector idle active
                                     (emacs-flutter-benchmark--sample session "hidden-animation" seconds))))))
      (emacs-flutter-close session)
      (when (window-live-p window) (set-window-buffer window original)))))

(defun emacs-flutter-benchmark-counter (bundle seconds &optional reverse-order)
  "Summarize the prebuilt Counter in BUNDLE for SECONDS per sample.
With REVERSE-ORDER or a prefix argument, measure Canvas before GPU."
  (interactive (list (read-directory-name "Counter bundle: ") 5 current-prefix-arg))
  (unless (> seconds 0)
    (user-error "The sample length must be positive"))
  (let ((load-path (cons bundle load-path)))
    (require 'emacs-flutter)
    (require 'emacs-flutter-egfx)
    (let* ((frame (selected-frame))
           (backends (append (when (egfx-available-p 'native-gpu frame) '(auto))
                             (when (egfx-available-p 'emacs-canvas frame) '(emacs-canvas)))))
      (unless backends (user-error "This frame has no EGFX presentation backend"))
      (let ((report (list :emacs emacs-version :system system-configuration
                          :samples (vconcat (mapcar
                                             (lambda (backend)
                                               (emacs-flutter-benchmark--backend bundle backend seconds))
                                             (if reverse-order (reverse backends) backends))))))
        (if (called-interactively-p 'interactive)
            (with-output-to-temp-buffer "*Flutter Canvas Benchmark Results*"
              (princ (json-serialize report)))
          report)))))

(provide 'emacs-flutter-benchmark)
;;; benchmark.el ends here
