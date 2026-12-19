#!/usr/bin/env bash
# test_89_bind.sh — `bind` (plan.md §6.74, LRM 23.11): a name in a bound
# instance's connections is the target module's, not the bind scope's own
# of the same name; an unknown target is a `bind` warning.
#
# Fixture: fixtures/bindsc.sv. Positions are 0-based:
#   line 8, char 37 — `bindt_sig` in `.a(bindt_sig)` of `bind bindt_tgt ...`
#   line 2          — bindt_tgt's `bindt_sig` (line 7: bindt_top's own)
#   line 9, char 7  — the unknown target `bindt_nowhere`

BIND_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/bindsc.sv"

section "bind: connections resolve in the target (plan.md §6.74)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "bind: definition of a connection name goes to the target's signal" "svlsp binary not found at ${SVLSP_BIN}"
    skip_test "bind: an unknown target is a bind warning" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "bind: definition of a connection name goes to the target's signal" \
    "(condition-case err
       (let* ((buf    (svlsp-test/open-file \"${BIND_FIXTURE}\"))
              (ok     (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (result (when ok
                        (with-current-buffer buf
                          (lsp-request \"textDocument/definition\"
                                       (list :textDocument (list :uri (lsp--buffer-uri))
                                             :position     (list :line 8 :character 37))))))
              (loc    (when result (if (vectorp result) (aref result 0) result)))
              (line   (when loc
                        (gethash \"line\" (gethash \"start\" (gethash \"range\" loc))))))
         (svlsp-test/close-file buf)
         line)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "2"

run_test "bind: an unknown target is a bind warning" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${BIND_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (ds  (when ok (with-current-buffer buf
                              (sit-for 2)
                              (lsp--get-buffer-diagnostics))))
              (got (mapconcat (lambda (d)
                                (format \"%d:%d:%s:%d:%s\"
                                        (gethash \"line\" (gethash \"start\" (gethash \"range\" d)))
                                        (gethash \"character\" (gethash \"start\" (gethash \"range\" d)))
                                        (gethash \"code\" d)
                                        (gethash \"severity\" d)
                                        (gethash \"message\" d)))
                              ds \";\")))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"9:7:bind:2:unknown bind target 'bindt_nowhere': no module, interface or instance of that name (LRM 23.11)\""
