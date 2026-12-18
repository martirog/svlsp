#!/usr/bin/env bash
# test_87_coverage_options.sh — covergroup `option` / `type_option` members
# (plan.md §6.72, LRM 19.7 Tables 19-1 to 19-4): completion by level, hover,
# and the `coverage` check's diagnostic.
#
# Fixture: fixtures/covopt.sv. Positions are 0-based:
#   line 8,  char 13 — `option.` in a coverpoint
#   line 15, char 21 — `covopt_gi.option.` in procedural code
#   line 6,  char 15 — `at_least` in `option.at_least = 2;`
#   line 4           — `option.bogus = 1;`

COV_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/covopt.sv"

section "covergroup options (plan.md §6.72)"

if [ ! -x "${SVLSP_BIN}" ]; then
    for name in \
        "coverage options: option. in a coverpoint offers its members, not name" \
        "coverage options: instance.option. leaves out the definition-only members" \
        "coverage options: hover on a member" \
        "coverage options: an unknown member is a coverage diagnostic"
    do
        skip_test "$name" "svlsp binary not found at ${SVLSP_BIN}"
    done
    return
fi

# The completion labels at LINE:CHAR, comma-joined in a fixed order of
# interest: each of WANTED that is present.
cov_labels() {
    local line="$1" char="$2" wanted="$3"
    echo "(condition-case err
       (let* ((buf    (svlsp-test/open-file \"${COV_FIXTURE}\"))
              (ok     (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (result (when ok
                        (with-current-buffer buf
                          (lsp-request \"textDocument/completion\"
                                       (list :textDocument (list :uri (lsp--buffer-uri))
                                             :position     (list :line ${line} :character ${char}))))))
              (items  (when (hash-table-p result) (gethash \"items\" result)))
              (labels (mapcar (lambda (i) (gethash \"label\" i)) items)))
         (svlsp-test/close-file buf)
         (mapconcat #'identity
                    (seq-filter (lambda (w) (member w labels)) '(${wanted}))
                    \",\"))
     (error (format \"elisp-error: %s\" (error-message-string err))))"
}

run_test "coverage options: option. in a coverpoint offers its members, not name" \
    "$(cov_labels 8 13 '"weight" "at_least" "auto_bin_max" "detect_overlap" "name" "per_instance" "cross_num_print_missing"')" \
    "\"weight,at_least,auto_bin_max,detect_overlap\""

run_test "coverage options: instance.option. leaves out the definition-only members" \
    "$(cov_labels 15 21 '"name" "comment" "goal" "per_instance" "auto_bin_max" "get_inst_coverage"')" \
    "\"name,comment,goal\""

run_test "coverage options: hover on a member" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${COV_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (h   (when ok
                     (with-current-buffer buf
                       (lsp-request \"textDocument/hover\"
                                    (list :textDocument (lsp--text-document-identifier)
                                          :position (list :line 6 :character 15))))))
              (v   (when (hash-table-p h) (gethash \"value\" (gethash \"contents\" h)))))
         (svlsp-test/close-file buf)
         (and (stringp v) (string-match-p \"Coverage option\\\\*\\\\* \`option.at_least\` → \`int\`\" v) t))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

run_test "coverage options: an unknown member is a coverage diagnostic" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${COV_FIXTURE}\"))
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
    "\"4:coverage:'bogus' is not a coverage option (LRM Table 19-1)\""
