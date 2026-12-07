#!/usr/bin/env bash
# test_86_linked_editing.sh — linked editing ranges (plan.md §6.62): on a
# class's name, the name and its end label. lsp-mode has no live linked
# editing (lsp-iedit-linked-ranges needs iedit), so the request is sent
# directly.
#
# Fixture: fixtures/linked_editing.sv. Positions are 0-based.

LNK_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/linked_editing.sv"

section "linked editing (textDocument/linkedEditingRange, plan.md §6.62)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "linked editing: a class name and its end label" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "linked editing: a class name and its end label" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${LNK_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (let ((r (lsp-request \"textDocument/linkedEditingRange\"
                                             (list :textDocument (lsp--text-document-identifier)
                                                   :position (list :line 1 :character 8)))))
                         (mapconcat (lambda (range)
                                      (let ((s (gethash \"start\" range)) (e (gethash \"end\" range)))
                                        (format \"%d:%d-%d\" (gethash \"line\" s) (gethash \"character\" s)
                                                (gethash \"character\" e))))
                                    (gethash \"ranges\" r) \",\"))))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"1:6-11,2:11-16\""
