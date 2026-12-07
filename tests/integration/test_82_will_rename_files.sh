#!/usr/bin/env bash
# test_82_will_rename_files.sh — `include names follow a renamed file
# (plan.md §6.66): rename-file of an included file, from its includer's
# buffer (lsp-mode advises rename-file and asks workspace/willRenameFiles
# first), rewrites the `include in that buffer.
#
# Uses a scratch temp directory (the rename changes the disk), outside
# SVLSP_ROOT: its own single-file workspace. Removed at the end.

section "willRenameFiles: \`include follows a renamed file (plan.md §6.66)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "rename-file updates the includer's \`include" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "rename-file updates the includer's \`include" \
    "(condition-case err
       (let* ((dir (make-temp-file \"svlsp_rename_test_\" t))
              (sub (expand-file-name \"sub\" dir))
              (top (expand-file-name \"rn_top.sv\" dir))
              (old (expand-file-name \"rn_b.svh\" sub))
              (new (expand-file-name \"rn_c.svh\" sub)))
         (unwind-protect
             (progn
               (make-directory sub)
               (with-temp-file old (insert \"typedef int rn_b_t;\\n\"))
               (with-temp-file top
                 (insert \"package rn_p;\\n  \`include \\\"sub/rn_b.svh\\\"\\nendpackage\\n\"))
               (let* ((buf (svlsp-test/open-file top))
                      (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15))))
                 (prog1
                     (when ok
                       (with-current-buffer buf
                         (sit-for 2) ; the didOpen compile records the include site
                         (rename-file old new)
                         (list (file-exists-p new)
                               (and (string-match \"\`include \\\"\\\\([^\\\"]*\\\\)\\\"\" (buffer-string))
                                    (match-string-no-properties 1 (buffer-string))))))
                   (svlsp-test/close-file buf))))
           (delete-directory dir t)))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "(t \"sub/rn_c.svh\")"
