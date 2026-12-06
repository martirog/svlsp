#!/usr/bin/env bash
# test_78_code_actions.sh — quick fixes through lsp-mode (plan.md §6.55):
# diagnostics carry source "svlsp" and a code; applying "Import" removes an
# unknown type's warning, "Add the missing arguments" a call's errors, and
# "Silence" the diagnostic it is offered for.
#
# Fixture: fixtures/code_actions_proj/cax_use.sv, in a project (the type
# check runs only under one).
# Positions are 0-based.

CAX_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/code_actions_proj/cax_use.sv"

section "code actions (textDocument/codeAction, plan.md §6.55)"

# Waits up to SECS for the buffer's diagnostics to satisfy PRED (on the list).
CAX_WAIT="(lambda (pred secs)
            (let ((deadline (+ (float-time) secs)))
              (while (and (not (funcall pred (lsp--get-buffer-diagnostics)))
                          (< (float-time) deadline))
                (sit-for 0.1))))"

# The messages of the current buffer's diagnostics on 0-based LINE.
CAX_ON="(lambda (line)
          (seq-filter (lambda (d) (= (lsp:position-line (lsp:range-start (lsp:diagnostic-range d)))
                                     line))
                      (lsp--get-buffer-diagnostics)))"

# Applies the code action titled TITLE for the diagnostics on LINE.
CAX_APPLY="(lambda (line title)
             (let* ((diags (funcall ${CAX_ON} line))
                    (actions (lsp-request \"textDocument/codeAction\"
                                          (list :textDocument (list :uri (lsp--buffer-uri))
                                                :range (lsp:diagnostic-range (car diags))
                                                :context (list :diagnostics (vconcat diags)))))
                    (action (seq-find (lambda (a) (equal (gethash \"title\" a) title)) actions)))
               (if action
                   (progn (lsp--apply-workspace-edit (gethash \"edit\" action)) t)
                 (format \"no action '%s' in %s\" title
                         (mapcar (lambda (a) (gethash \"title\" a)) actions)))))"

if [ ! -x "${SVLSP_BIN}" ]; then
    for name in "diagnostics carry source and code" "Import removes an unknown type" \
                "Add the missing arguments" "Silence on this line"; do
        skip_test "$name" "svlsp binary not found at ${SVLSP_BIN}"
    done
    return
fi

run_test "diagnostics carry source and code" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${CAX_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (goto-char (point-max)) (insert \" \") (delete-char -1)
                       (funcall ${CAX_WAIT} (lambda (ds) (funcall ${CAX_ON} 4)) 15)
                       (let ((d (car (funcall ${CAX_ON} 4))))
                         (format \"%s/%s\" (lsp:diagnostic-source? d) (lsp:diagnostic-code? d)))))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"svlsp/reference\""

run_test "Import removes an unknown type" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${CAX_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (goto-char (point-max)) (insert \" \") (delete-char -1)
                       (funcall ${CAX_WAIT} (lambda (ds) (funcall ${CAX_ON} 4)) 15)
                       (let ((r (funcall ${CAX_APPLY} 4 \"Import cax_pkg::cax_item\")))
                         (if (not (eq r t)) r
                           (funcall ${CAX_WAIT}
                                    (lambda (ds) (not (seq-find (lambda (d) (string-match-p \"cax_item\" (lsp:diagnostic-message d))) ds)))
                                    15)
                           (list (string-match-p \"  import cax_pkg::cax_item;\" (buffer-string))
                                 (length (seq-filter (lambda (d) (string-match-p \"cax_item\" (lsp:diagnostic-message d)))
                                                     (lsp--get-buffer-diagnostics))))))))))
         (svlsp-test/close-file buf)
         (if (and (consp got) (car got) (= (cadr got) 0)) t got))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

run_test "Add the missing arguments" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${CAX_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (goto-char (point-max)) (insert \" \") (delete-char -1)
                       (funcall ${CAX_WAIT} (lambda (ds) (funcall ${CAX_ON} 5)) 15)
                       (let ((r (funcall ${CAX_APPLY} 5 \"Add the missing arguments\")))
                         (if (not (eq r t)) r
                           (funcall ${CAX_WAIT} (lambda (ds) (null (funcall ${CAX_ON} 5))) 15)
                           (list (string-match-p \"cax_f(.a(), .b())\" (buffer-string))
                                 (length (funcall ${CAX_ON} 5)))))))))
         (svlsp-test/close-file buf)
         (if (and (consp got) (car got) (= (cadr got) 0)) t got))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

run_test "Silence on this line" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${CAX_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (goto-char (point-max)) (insert \" \") (delete-char -1)
                       (funcall ${CAX_WAIT} (lambda (ds) (funcall ${CAX_ON} 4)) 15)
                       (let ((r (funcall ${CAX_APPLY} 4 \"Silence reference on this line\")))
                         (if (not (eq r t)) r
                           ;; The comment pushed the declaration down a line.
                           (funcall ${CAX_WAIT}
                                    (lambda (ds) (not (seq-find (lambda (d) (string-match-p \"cax_item\" (lsp:diagnostic-message d))) ds)))
                                    15)
                           (list (string-match-p \"  // svlsp-disable-next-line reference\" (buffer-string))
                                 (length (seq-filter (lambda (d) (string-match-p \"cax_item\" (lsp:diagnostic-message d)))
                                                     (lsp--get-buffer-diagnostics))))))))))
         (svlsp-test/close-file buf)
         (if (and (consp got) (car got) (= (cadr got) 0)) t got))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"
