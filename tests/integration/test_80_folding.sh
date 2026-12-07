#!/usr/bin/env bash
# test_80_folding.sh — folding ranges through lsp-mode (plan.md §6.57):
# lsp--get-folding-ranges (what lsp-origami folds with) over a small file,
# as "first line-last line kind", 1-based.
#
# Fixture: fixtures/folding.sv.

FLD_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/folding.sv"

section "folding ranges (textDocument/foldingRange, plan.md §6.57)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "folding: blocks, comments, imports, \`ifdef" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "folding: blocks, comments, imports, \`ifdef" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${FLD_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (mapconcat (lambda (r)
                                    (format \"%d-%d%s\"
                                            (line-number-at-pos (lsp--folding-range-beg r))
                                            (line-number-at-pos (lsp--folding-range-end r))
                                            (if (lsp--folding-range-kind r)
                                                (concat \" \" (lsp--folding-range-kind r)) \"\")))
                                  (sort (copy-sequence (lsp--get-folding-ranges))
                                        (lambda (a b) (< (lsp--folding-range-beg a)
                                                         (lsp--folding-range-beg b))))
                                  \",\")))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"1-2 comment,3-13,4-5 imports,6-9,7-8,11-12 region\""
