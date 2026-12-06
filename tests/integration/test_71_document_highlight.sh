#!/usr/bin/env bash
# test_71_document_highlight.sh — textDocument/documentHighlight through
# lsp-mode (plan.md §6.51): the uses of a local and of a class member in
# the file, the declaration as Write (3), the rest as Text (1).
#
# Fixture: fixtures/doc_highlight.sv. Positions are 0-based.

DHL_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/doc_highlight.sv"

section "document highlight (textDocument/documentHighlight, plan.md §6.51)"

# "line:char:kind" of each highlight at LINE:CHAR, space-separated.
DHL_AT="(lambda (line char)
          (mapconcat
            (lambda (h)
              (let ((start (lsp:range-start (lsp:document-highlight-range h))))
                (format \"%s:%s:%s\" (lsp:position-line start) (lsp:position-character start)
                        (lsp:document-highlight-kind? h))))
            (lsp-request \"textDocument/documentHighlight\"
                         (list :textDocument (list :uri (lsp--buffer-uri))
                               :position (list :line line :character char)))
            \" \"))"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "the server offers documentHighlight" "svlsp binary not found at ${SVLSP_BIN}"
    skip_test "a local: only its own function's uses" "svlsp binary not found at ${SVLSP_BIN}"
    skip_test "a member: bare and through this." "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "the server offers documentHighlight" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${DHL_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf
                              (and (lsp-feature? \"textDocument/documentHighlight\") t)))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

run_test "a local: only its own function's uses" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${DHL_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf (funcall ${DHL_AT} 5 4)))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"4:8:3 5:4:1 6:21:1\""

run_test "a member: bare and through this." \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${DHL_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf (funcall ${DHL_AT} 6 9)))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"2:6:3 5:14:1 6:9:1\""
