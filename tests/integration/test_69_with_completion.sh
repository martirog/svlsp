#!/usr/bin/env bash
# test_69_with_completion.sh — plan.md §6.49 through lsp-mode: completion
# inside an inline constraint (S1), a macro's constraint argument (S2), an
# array method's `with (item.` (S3), a sequence body (S4) and after `$`
# (S5).
#
# Fixture: fixtures/with_completion.sv. Positions are 0-based; each one is
# inside a written name, so only the text before it is the prefix.

WC_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/with_completion.sv"

section "completion inside with blocks, constraints and assertions (plan.md §6.49)"

# wc_test <name> <line> <char> <labels that must be present> <labels that must not>
wc_test() {
    run_test "$1" \
        "(condition-case err
           (let* ((buf (svlsp-test/open-file \"${WC_FIXTURE}\"))
                  (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
                  (got (when ok
                         (with-current-buffer buf
                           (let* ((result (lsp-request \"textDocument/completion\"
                                                       (list :textDocument (list :uri (lsp--buffer-uri))
                                                             :position     (list :line $2 :character $3))))
                                  (items  (cond ((hash-table-p result) (gethash \"items\" result))
                                                ((listp result) result)))
                                  (labels (mapcar (lambda (i) (gethash \"label\" i)) items)))
                             (if (and (seq-every-p (lambda (l) (member l labels)) '($4))
                                      (not (seq-some (lambda (l) (member l labels)) '($5))))
                                 t
                               (format \"labels: %S\" labels)))))))
             (svlsp-test/close-file buf)
             got)
         (error (format \"elisp-error: %s\" (error-message-string err))))" \
        "t"
}

wc_test "S1: an inline constraint offers the randomized object's members" \
    14 41 '"wc_addr"' '"wc_local"'
wc_test "S2: a macro's constraint argument offers the randomized object's members" \
    15 31 '"wc_len"' '"wc_local"'
wc_test "S3: an array method's item. offers the element's members and index" \
    16 33 '"wc_addr" "index"' '"wc_local"'
wc_test "S4: a sequence body offers its formal arguments" \
    21 23 '"wc_aa"' ''
wc_test "S5: \$ro offers \$rose" \
    23 37 '"$rose"' '"rose"'
