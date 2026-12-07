#!/usr/bin/env bash
# test_85_semantic_tokens.sh — semantic tokens through lsp-mode (plan.md
# §6.63 S1): with lsp-semantic-tokens-enable, a class's name, a class
# property and a `define's name get lsp-mode's faces for their types.
#
# Fixture: fixtures/semantic_tokens.sv.

SMT_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/semantic_tokens.sv"

section "semantic tokens (plan.md §6.63)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "semantic tokens: faces on a class, a property and a macro" \
        "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

# The face at the start of each of three names, once lsp-mode applied them.
run_test "semantic tokens: faces on a class, a property and a macro" \
    "(condition-case err
       (let ((lsp-semantic-tokens-enable t))
         (let* ((buf (svlsp-test/open-file \"${SMT_FIXTURE}\"))
                (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
                (got (when ok
                       (with-current-buffer buf
                         (let ((face-at (lambda (s)
                                          (goto-char (point-min))
                                          (search-forward s)
                                          (let ((f (get-text-property (match-beginning 0) 'face)))
                                            (if (listp f) f (list f)))))
                               (deadline (+ (float-time) 15))
                               result)
                           (while (and (< (float-time) deadline)
                                       (not (memq 'lsp-face-semhl-class (funcall face-at \"smt_c\"))))
                             (font-lock-ensure)
                             (sit-for 0.2))
                           ;; Each name's type face, among the faces there.
                           (mapcar (lambda (pair)
                                     (and (memq (cdr pair) (funcall face-at (car pair))) (cdr pair)))
                                   '((\"smt_c\" . lsp-face-semhl-class)
                                     (\"smt_cnt\" . lsp-face-semhl-property)
                                     (\"SMT_W\" . lsp-face-semhl-macro))))))))
           (svlsp-test/close-file buf)
           got))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "(lsp-face-semhl-class lsp-face-semhl-property lsp-face-semhl-macro)"
