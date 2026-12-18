#!/usr/bin/env bash
# test_88_implicit_return_type.sh — a function without a return type
# returns logic (plan.md §6.73, LRM 13.4): hover shows it, marked implicit;
# a non-void function's bare `return;` is a `return` diagnostic.
#
# Fixture: fixtures/rettype.sv. Positions are 0-based:
#   line 2, char 18 — `rettype_f` in its declaration
#   line 6          — `return;` in `function int rettype_g()`

RT_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/rettype.sv"

section "implicit return types and the return check (plan.md §6.73)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "implicit return type: hover shows logic [7:0], marked implicit" "svlsp binary not found at ${SVLSP_BIN}"
    skip_test "return check: a non-void function's bare return" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "implicit return type: hover shows logic [7:0], marked implicit" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${RT_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (h   (when ok
                     (with-current-buffer buf
                       (lsp-request \"textDocument/hover\"
                                    (list :textDocument (lsp--text-document-identifier)
                                          :position (list :line 2 :character 18))))))
              (v   (when (hash-table-p h) (gethash \"value\" (gethash \"contents\" h)))))
         (svlsp-test/close-file buf)
         (and (stringp v)
              (string-prefix-p \"**Function** \`logic [7:0] rettype_f(int x)\` (implicit return type, LRM 13.4)\" v)
              t))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

run_test "return check: a non-void function's bare return" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${RT_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (ds  (when ok (with-current-buffer buf
                              (sit-for 2)
                              (lsp--get-buffer-diagnostics))))
              (got (mapconcat (lambda (d)
                                (format \"%d:%s:%s\"
                                        (gethash \"line\" (gethash \"start\" (gethash \"range\" d)))
                                        (gethash \"code\" d)
                                        (gethash \"message\" d)))
                              ds \";\")))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"6:return:a non-void function's return needs a value (LRM 13.4.1)\""
