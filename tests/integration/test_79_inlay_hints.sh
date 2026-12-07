#!/usr/bin/env bash
# test_79_inlay_hints.sh — argument-name inlay hints through lsp-mode
# (plan.md §6.56): lsp-update-inlay-hints over the buffer puts `formal:`
# before each positional argument -- a call's and an instance's -- and
# none before named ones.
#
# Fixture: fixtures/inlay_hints.sv.

IHX_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/inlay_hints.sv"

section "inlay hints (textDocument/inlayHint, plan.md §6.56)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "inlay hints: positional arguments labelled" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

# "line:text" of each hint overlay, in buffer order.
run_test "inlay hints: positional arguments labelled" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${IHX_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (let ((deadline (+ (float-time) 15)) found)
                         (while (and (null found) (< (float-time) deadline))
                           (lsp-update-inlay-hints (point-min) (point-max))
                           (let ((d2 (+ (float-time) 2)))
                             (while (and (< (float-time) d2)
                                         (null (seq-filter (lambda (o) (overlay-get o 'lsp-inlay-hint))
                                                           (overlays-in (point-min) (point-max)))))
                               (sit-for 0.1)))
                           (setq found (seq-filter (lambda (o) (overlay-get o 'lsp-inlay-hint))
                                                   (overlays-in (point-min) (point-max)))))
                         (mapconcat (lambda (o)
                                      (format \"%d:%s\" (line-number-at-pos (overlay-start o))
                                              (substring-no-properties (overlay-get o 'before-string))))
                                    (sort found (lambda (a b) (< (overlay-start a) (overlay-start b))))
                                    \",\"))))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"8:clk: ,8:rst: ,9:a: ,9:b: \""
