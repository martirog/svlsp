#!/usr/bin/env bash
# test_75_type_definition.sh — go to type definition and go to declaration
# through lsp-mode (plan.md §6.59).
#
# Fixture: fixtures/type_def.sv. Positions are 0-based.

TDEF_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/type_def.sv"

section "type definition and declaration (plan.md §6.59)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "lsp-find-type-definition: a queue of a class" "svlsp binary not found at ${SVLSP_BIN}"
    skip_test "declaration: an out-of-class body goes to its prototype" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

# lsp-find-type-definition from tdef_q's use lands on the class name.
run_test "lsp-find-type-definition: a queue of a class" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${TDEF_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              got)
         (when ok
           (with-current-buffer buf
             (goto-char (point-min))
             (search-forward \"initial tdef_q\")
             (backward-char 2)
             (lsp-find-type-definition)
             (setq got (format \"%s:%s\" (1- (line-number-at-pos)) (current-column)))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"1:6\""

run_test "declaration: an out-of-class body goes to its prototype" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${TDEF_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (let* ((loc (lsp-request \"textDocument/declaration\"
                                                (list :textDocument (list :uri (lsp--buffer-uri))
                                                      :position (list :line 5 :character 25))))
                              (loc (if (vectorp loc) (elt loc 0) loc))
                              (s (lsp:range-start (lsp:location-range loc))))
                         (format \"%s:%s\" (lsp:position-line s) (lsp:position-character s)))))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"3:23\""
