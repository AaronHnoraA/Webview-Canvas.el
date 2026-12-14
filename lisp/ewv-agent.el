;;; ewv-agent.el --- Scoped operations for application WebViews -*- lexical-binding: t; -*-

;; SPDX-License-Identifier: GPL-3.0-or-later

(require 'ewv)

(defconst ewv-agent--operations
  '(view.list view.state view.inspect view.navigate view.click view.type view.press
    view.scroll view.screenshot view.call))

(cl-defstruct (ewv-agent-capability (:constructor ewv-agent--make-capability))
  view origin operations revoked unsubscribe on-revoke)

(defvar ewv-agent--dom-source nil)

(defun ewv-agent-grant (view operations &optional on-revoke)
  "Give OPERATIONS for VIEW to an explicitly authorized caller.
The capability is bound to VIEW's current origin.
Call ON-REVOKE with no arguments when the capability ends."
  (let ((origin (ewv--origin (ewv-view-url view))))
    (unless (and origin (not (ewv-view-closed view))
                 operations (seq-every-p (lambda (operation) (memq operation ewv-agent--operations))
                                         operations))
      (user-error "Grant requires a live application origin and named view operations"))
    (let ((grant (ewv-agent--make-capability :view view :origin origin
                                            :operations (copy-sequence operations) :on-revoke on-revoke)))
      (setf (ewv-agent-capability-unsubscribe grant)
            (list (ewv-subscribe view 'closed (lambda (&rest _) (ewv-agent-revoke grant)))
                  (ewv-subscribe view 'navigation
                                 (lambda (owner _)
                                   (let ((current (ewv--origin (ewv-view-url owner))))
                                     (when (and (not (equal current origin))
                                                (or current (not (ewv-view-loading owner))))
                                       (ewv-agent-revoke grant)))))))
      grant)))

(defun ewv-agent-revoke (capability)
  "Revoke CAPABILITY and decline its later results."
  (unless (ewv-agent-capability-revoked capability)
    (setf (ewv-agent-capability-revoked capability) t)
    (mapc #'funcall (ewv-agent-capability-unsubscribe capability))
    (let ((notify (ewv-agent-capability-on-revoke capability)))
      (setf (ewv-agent-capability-unsubscribe capability) nil
            (ewv-agent-capability-on-revoke capability) nil)
      (when notify (funcall notify)))))

(defun ewv-agent-authorized-p (capability operation)
  "Return whether CAPABILITY currently authorizes OPERATION."
  (let ((view (ewv-agent-capability-view capability)))
    (and (not (ewv-agent-capability-revoked capability))
         (not (ewv-view-closed view))
         (memq operation (ewv-agent-capability-operations capability))
         (equal (ewv-agent-capability-origin capability) (ewv--origin (ewv-view-url view))))))

(defun ewv-agent--dom-script (view origin operation params)
  (let* ((name (substring (symbol-name operation) (length "view.")))
         (source (or ewv-agent--dom-source
                     (setq ewv-agent--dom-source
                           (with-temp-buffer
                             (insert-file-contents (expand-file-name "ewv-dom.js" ewv--assets))
                             (buffer-string))))))
    (format "%s(%s,%s,%s,%d)" source (webview-canvas--json origin) (webview-canvas--json name)
            (if params (webview-canvas--json params) "{}") (ewv-view-route-revision view))))

(defun ewv-agent--dom-call (view origin operation params callback)
  (ewv-eval-js view (format "JSON.stringify(%s)" (ewv-agent--dom-script view origin operation params))
               (lambda (reply error)
                 (funcall callback (plist-get reply :value)
                          (or error (when-let* ((detail (plist-get reply :error)))
                                      (format "%s: %s" (plist-get reply :code) detail)))))))

(defun ewv-agent-call (capability operation params callback)
  "Call an authorized OPERATION with PARAMS. Deliver (VALUE ERROR) to CALLBACK."
  (unless (ewv-agent-authorized-p capability operation)
    (user-error "View operation is not authorized"))
  (let* ((view (ewv-agent-capability-view capability))
         (origin (ewv-agent-capability-origin capability))
         (reply (lambda (value error)
                  (if (ewv-agent-authorized-p capability operation)
                      (funcall callback value error)
                    (funcall callback nil "View authorization ended")))))
    (cond
     ((eq operation 'view.state) (funcall reply (ewv-state view) nil))
     ((and (not (memq operation '(view.list view.navigate))) (ewv-view-loading view))
      (funcall reply nil "view_loading: Wait for the page to finish loading"))
     ((and (not (memq operation '(view.list view.navigate))) (ewv-view-failure view))
      (funcall reply nil "view_failed: The page failed to load"))
     (t
      (pcase operation
      ('view.list
       (funcall reply (vector (list :name (buffer-name (ewv-buffer view)) :url (ewv-view-url view))) nil))
      ('view.navigate
       (let ((url (plist-get params :url)))
         (unless (equal origin (ewv--origin url)) (user-error "Navigation leaves the authorized origin"))
         (let ((accepted (ewv-navigate view url)))
           (funcall callback accepted (unless accepted "WebView navigation failed")))))
      ('view.call (ewv-request view (plist-get params :method) (plist-get params :params) reply))
      ('view.screenshot
       (if (not (equal origin (ewv--origin (ewv--call-native view 'url))))
           (funcall callback nil "View is outside its authorized origin")
         (let* ((directory (make-temp-file "ewv-capture-" t))
                (path (expand-file-name "page.png" directory)))
           (condition-case failure
               (ewv-screenshot
                view path
                (lambda (value error)
                  (if (and (not error) (ewv-agent-authorized-p capability operation)
                           (equal origin (ewv--origin (ewv--call-native view 'url))))
                      (funcall callback value nil)
                    (delete-directory directory t)
                    (funcall callback nil (or error "View authorization ended"))))
                (eq t (plist-get params :fullPage)))
             (error
              (delete-directory directory t)
              (funcall callback nil (error-message-string failure)))))))
        (_ (ewv-agent--dom-call view origin operation params reply)))))))

(provide 'ewv-agent)
;;; ewv-agent.el ends here
