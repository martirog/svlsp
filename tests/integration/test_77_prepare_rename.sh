#!/usr/bin/env bash
# test_77_prepare_rename.sh — textDocument/prepareRename through lsp-mode
# (plan.md §6.61): a local's range and name, and a keyword's refusal.
#
# Fixture: fixtures/prep_rename.sv. Positions are 0-based.

PRN_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/prep_rename.sv"

section "prepare rename (textDocument/prepareRename, plan.md §6.61)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "a local: its range and name" "svlsp binary not found at ${SVLSP_BIN}"
    skip_test "a keyword: refused with the reason" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "a local: its range and name" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${PRN_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (let* ((r (lsp-request \"textDocument/prepareRename\"
                                              (list :textDocument (list :uri (lsp--buffer-uri))
                                                    :position (list :line 4 :character 6))))
                              (s (lsp:range-start (gethash \"range\" r))))
                         (format \"%s %s:%s\" (gethash \"placeholder\" r)
                                 (lsp:position-line s) (lsp:position-character s)))))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"prn_local 4:4\""

run_test "a keyword: refused with the reason" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${PRN_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (condition-case e
                           (progn (lsp-request \"textDocument/prepareRename\"
                                               (list :textDocument (list :uri (lsp--buffer-uri))
                                                     :position (list :line 3 :character 11)))
                                  \"no error\")
                         (error (if (string-match-p \"is a SystemVerilog keyword\"
                                                    (error-message-string e))
                                    \"refused\"
                                  (error-message-string e))))))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"refused\""
