#!/usr/bin/env bash
# test_81_selection_range.sh — expand selection through lsp-mode (plan.md
# §6.58): three lsp-extend-selection steps from inside a call's argument
# select the word, the arguments, then the parenthesized list.
#
# Fixture: fixtures/selection.sv.

SEL_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/selection.sv"

section "selection ranges (textDocument/selectionRange, plan.md §6.58)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "selection: word, arguments, brackets, statement" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "selection: word, arguments, brackets, statement" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${SEL_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (transient-mark-mode 1)
                       (goto-char (point-min))
                       (search-forward \"sel_a\")
                       (let (steps)
                         (dotimes (_ 4)
                           (lsp-extend-selection)
                           (push (buffer-substring-no-properties (region-beginning) (region-end)) steps))
                         (mapconcat #'identity (nreverse steps) \"|\"))))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"sel_arg|sel_arg, b|(sel_arg, b)|x = cfg.get(sel_arg, b);\""
