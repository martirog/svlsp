#!/usr/bin/env bash
# test_72_implementation.sh — textDocument/implementation through lsp-mode
# (plan.md §6.52): a call through a base handle goes to every override's
# body; a class goes to its subclasses.
#
# Fixture: fixtures/goto_impl.sv. Positions are 0-based.

GIMP_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/goto_impl.sv"

section "go to implementation (textDocument/implementation, plan.md §6.52)"

# "line:char" of each location at LINE:CHAR, sorted, space-separated.
GIMP_AT="(lambda (line char)
           (let ((locs (lsp-request \"textDocument/implementation\"
                                    (list :textDocument (list :uri (lsp--buffer-uri))
                                          :position (list :line line :character char)))))
             (mapconcat #'identity
                        (sort (mapcar (lambda (l)
                                        (let ((s (lsp:range-start (lsp:location-range l))))
                                          (format \"%s:%s\" (lsp:position-line s)
                                                  (lsp:position-character s))))
                                      (if (vectorp locs) (append locs nil) locs))
                              #'string<)
                        \" \")))"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "a virtual call: every override's body" "svlsp binary not found at ${SVLSP_BIN}"
    skip_test "a class: its subclasses" "svlsp binary not found at ${SVLSP_BIN}"
    skip_test "the server offers implementation" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "a virtual call: every override's body" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${GIMP_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf (funcall ${GIMP_AT} 12 12)))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"2:24 5:16 8:16\""

run_test "a class: its subclasses" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${GIMP_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf (funcall ${GIMP_AT} 1 6)))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"4:6 7:6\""

run_test "the server offers implementation" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${GIMP_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (and (lsp-feature? \"textDocument/implementation\") t)))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"
