#!/usr/bin/env bash
# test_74_call_hierarchy.sh — call hierarchy through lsp-mode (plan.md
# §6.54): prepare, incoming and outgoing calls with lsp-request, and
# lsp-treemacs-call-hierarchy rendering its buffer (lsp-treemacs loaded
# from ~/.emacs.d/elpa when it is there, as test_73).
#
# Fixture: fixtures/call_hier.sv. Positions are 0-based.

CHY_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/call_hier.sv"

section "call hierarchy (plan.md §6.54)"

# Sorted "name:ranges" of METHOD's (incomingCalls / outgoingCalls) result
# for the item prepared at LINE:CHAR; KEY is "from" or "to".
CHY_CALLS="(lambda (line char method key)
             (let* ((items (lsp-request \"textDocument/prepareCallHierarchy\"
                                        (list :textDocument (list :uri (lsp--buffer-uri))
                                              :position (list :line line :character char))))
                    (calls (lsp-request method (list :item (elt items 0)))))
               (mapconcat #'identity
                          (sort (mapcar (lambda (c)
                                          (format \"%s:%s\" (gethash \"name\" (gethash key c))
                                                  (length (gethash \"fromRanges\" c))))
                                        (append calls nil))
                                #'string<)
                          \" \")))"

if [ ! -x "${SVLSP_BIN}" ]; then
    for name in "incoming calls of a method" "outgoing calls of a function" \
                "lsp-treemacs-call-hierarchy renders"; do
        skip_test "$name" "svlsp binary not found at ${SVLSP_BIN}"
    done
    return
fi

run_test "incoming calls of a method" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${CHY_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf
                              (funcall ${CHY_CALLS} 2 24 \"callHierarchy/incomingCalls\" \"from\")))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"chy_all:1 chy_top:1\""

run_test "outgoing calls of a function" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${CHY_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf
                              (funcall ${CHY_CALLS} 8 16 \"callHierarchy/outgoingCalls\" \"to\")))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"chy_helper:1 chy_step:1 chy_tick:1\""

if [ -z "$(ls -d "${HOME}"/.emacs.d/elpa/lsp-treemacs-* 2>/dev/null | head -1)" ]; then
    skip_test "lsp-treemacs-call-hierarchy renders" "lsp-treemacs not in ~/.emacs.d/elpa"
    return
fi

run_test "lsp-treemacs-call-hierarchy renders" \
    "(condition-case err
       (progn
         (dolist (pkg '(\"treemacs\" \"lsp-treemacs\" \"cfrs\" \"pfuture\" \"hydra\" \"ace-window\"
                        \"avy\" \"posframe\"))
           (dolist (dir (file-expand-wildcards
                         (expand-file-name (concat pkg \"-[0-9]*\") \"~/.emacs.d/elpa\")))
             (when (file-directory-p dir) (add-to-list 'load-path dir t))))
         (require 'lsp-treemacs)
         (let* ((buf (svlsp-test/open-file \"${CHY_FIXTURE}\"))
                (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
                got)
           (when ok
             (with-current-buffer buf
               (goto-char (point-min))
               (search-forward \"function void chy_step\")
               (backward-char 2)
               (save-window-excursion
                 (lsp-treemacs-call-hierarchy nil)
                 (sit-for 0.5)
                 (setq got (with-current-buffer \"*Call Hierarchy*\"
                             (and (string-match-p \"chy_step\" (buffer-string)) t))))))
           (ignore-errors (kill-buffer \"*Call Hierarchy*\"))
           (svlsp-test/close-file buf)
           got))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"
