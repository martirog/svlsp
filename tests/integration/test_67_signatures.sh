#!/usr/bin/env bash
# test_67_signatures.sh — function/task signatures through a real client
# (plan.md §6.46): hover shows the signature and the doc, a completion item
# carries the arguments in labelDetails, resolve gives the signature line
# and the doc, and documentSymbol's detail is `int (int a, int b)`.
#
# Fixture: fixtures/doc_comments.sv (shared with test_42). Positions are
# 0-based (line, character):
#   8:15  function int dcmt_add(int a, int b);   the declaration
#   12:4  dcmt_add(1, 2);                        a call
#   12:9  after `dcmt_` in that call             completion probe

FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/doc_comments.sv"

section "function/task signatures (hover, completion, document symbols)"

# sig_request <method> <params-elisp>: elisp evaluating to the response.
sig_request() {
    echo "(let* ((lsp-response-timeout 60)
                  (buf    (svlsp-test/open-file \"${FIXTURE}\"))
                  (ok     (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
                  (result (when ok
                            (with-current-buffer buf
                              (lsp-request \"$1\" $2)))))
             (svlsp-test/close-file buf)
             result)"
}

hover_params() {
    echo "(list :textDocument (list :uri (lsp--buffer-uri))
                :position     (list :line $1 :character $2))"
}

if [ ! -x "${SVLSP_BIN}" ]; then
    for name in \
        "hover on a declaration shows the signature and the doc" \
        "hover on a call shows the same text" \
        "completion item carries the arguments in labelDetails" \
        "completion resolve gives the signature line and the doc" \
        "documentSymbol detail shows the arguments"
    do
        skip_test "$name" "svlsp binary not found at ${SVLSP_BIN}"
    done
else
    run_test "hover on a declaration shows the signature and the doc" \
        "(condition-case err
           (let* ((result $(sig_request textDocument/hover "$(hover_params 8 15)"))
                  (value  (when result (gethash \"value\" (gethash \"contents\" result)))))
             (if (and value
                      (string-match-p (regexp-quote \"**Function** \`int dcmt_add(int a, int b)\`\") value)
                      (string-match-p (regexp-quote \"Adds two numbers.\") value))
                 t
               value))
         (error (format \"elisp-error: %s\" (error-message-string err))))" \
        "t"

    run_test "hover on a call shows the same text" \
        "(condition-case err
           (let* ((decl $(sig_request textDocument/hover "$(hover_params 8 15)"))
                  (call $(sig_request textDocument/hover "$(hover_params 12 4)")))
             (if (and decl call
                      (equal (gethash \"value\" (gethash \"contents\" decl))
                             (gethash \"value\" (gethash \"contents\" call))))
                 t
               (list decl call)))
         (error (format \"elisp-error: %s\" (error-message-string err))))" \
        "t"

    run_test "completion item carries the arguments in labelDetails" \
        "(condition-case err
           (let* ((items $(sig_request textDocument/completion "$(hover_params 12 9)"))
                  (list  (if (hash-table-p items) (gethash \"items\" items) items))
                  (item  (seq-find (lambda (it) (equal (gethash \"label\" it) \"dcmt_add\")) list))
                  (ld    (when item (gethash \"labelDetails\" item))))
             (cond ((not item) \"no dcmt_add item\")
                   ((not ld) (format \"no labelDetails, detail %S\" (gethash \"detail\" item)))
                   (t (list (gethash \"detail\" ld) (gethash \"detail\" item)))))
         (error (format \"elisp-error: %s\" (error-message-string err))))" \
        "(\"(int a, int b)\" \"int\")"

    run_test "completion resolve gives the signature line and the doc" \
        "(condition-case err
           (let* ((lsp-response-timeout 60)
                  (buf    (svlsp-test/open-file \"${FIXTURE}\"))
                  (ok     (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
                  (items  (when ok
                            (with-current-buffer buf
                              (lsp-request \"textDocument/completion\" $(hover_params 12 9)))))
                  (list   (if (hash-table-p items) (gethash \"items\" items) items))
                  (item   (seq-find (lambda (it) (equal (gethash \"label\" it) \"dcmt_add\")) list))
                  (resolved (when item
                              (with-current-buffer buf
                                (lsp-request \"completionItem/resolve\" item))))
                  (doc    (when resolved (gethash \"documentation\" resolved))))
             (svlsp-test/close-file buf)
             (if (not resolved) \"nothing resolved\"
               (list (gethash \"detail\" resolved)
                     (if (hash-table-p doc) (gethash \"value\" doc) doc))))
         (error (format \"elisp-error: %s\" (error-message-string err))))" \
        "(\"int dcmt_add(int a, int b)\" \"Adds two numbers.\")"

    run_test "documentSymbol detail shows the arguments" \
        "(condition-case err
           (let* ((syms $(sig_request textDocument/documentSymbol "(list :textDocument (list :uri (lsp--buffer-uri)))"))
                  (add  (seq-find (lambda (s) (equal (gethash \"name\" s) \"dcmt_add\")) syms))
                  (run  (seq-find (lambda (s) (equal (gethash \"name\" s) \"dcmt_run\")) syms)))
             (list (and add (gethash \"detail\" add)) (and run (gethash \"detail\" run))))
         (error (format \"elisp-error: %s\" (error-message-string err))))" \
        "(\"int (int a, int b)\" \"void ()\")"
fi
