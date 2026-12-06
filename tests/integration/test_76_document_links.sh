#!/usr/bin/env bash
# test_76_document_links.sh — `include file names as links through
# lsp-mode (plan.md §6.60).
#
# Fixture: fixtures/incctx_top.sv (test_45's), which includes
# incctx_a.svh and incctx_b.svh. Positions are 0-based.

PLK_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/incctx_top.sv"

section "document links (textDocument/documentLink, plan.md §6.60)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "each include's file name links to its file" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "each include's file name links to its file" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${PLK_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (mapconcat
                        (lambda (l)
                          (let ((s (lsp:range-start (lsp:document-link-range l))))
                            (format \"%s:%s:%s\" (lsp:position-line s) (lsp:position-character s)
                                    (file-name-nondirectory
                                     (lsp--uri-to-path (lsp:document-link-target? l))))))
                        (lsp-request \"textDocument/documentLink\"
                                     (list :textDocument (list :uri (lsp--buffer-uri))))
                        \" \")))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"8:12:incctx_a.svh 9:12:incctx_b.svh\""
