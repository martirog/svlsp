#!/usr/bin/env bash
# test_83_formatting.sh — formatting through the project's formatter
# (plan.md §6.65): in a temp project whose .svlsp.json names a fake
# formatter (upper-cases its input), lsp-format-buffer rewrites the buffer
# with its output, and lsp-format-region only the lines it covers.
#
# A scratch temp directory outside SVLSP_ROOT: its own workspace. Removed
# at the end.

section "formatting through an external formatter (plan.md §6.65)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "lsp-format-buffer runs the project's formatter" "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

run_test "lsp-format-buffer runs the project's formatter" \
    "(condition-case err
       (let* ((dir (make-temp-file \"svlsp_format_test_\" t))
              (fmt (expand-file-name \"upper.sh\" dir))
              (top (expand-file-name \"fmt_top.sv\" dir)))
         (unwind-protect
             (progn
               (with-temp-file fmt
                 (insert \"#!/bin/sh\\n\"
                         \"if [ \\\"\$1\\\" = --lines ]; then\\n\"
                         \"  awk -v r=\\\"\$2\\\" 'BEGIN{split(r,a,\\\"-\\\")} NR>=a[1]&&NR<=a[2]{print toupper(\$0);next}{print}'\\n\"
                         \"else tr a-z A-Z; fi\\n\"))
               (set-file-modes fmt #o755)
               (with-temp-file (expand-file-name \".svlsp.json\" dir)
                 (insert (format \"{\\\"files\\\": [\\\"fmt_top.sv\\\"], \\\"formatter\\\": {\\\"command\\\": [\\\"%s\\\"], \\\"rangeArgs\\\": [\\\"--lines\\\", \\\"{startLine}-{endLine}\\\"]}}\" fmt)))
               (with-temp-file top (insert \"module fmt_m;\\n  wire a;\\n  wire b;\\nendmodule\\n\"))
               (let* ((buf (svlsp-test/open-file top))
                      (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15))))
                 (prog1
                     (when ok
                       (with-current-buffer buf
                         ;; Lines 2-3 only.
                         (lsp-format-region (save-excursion (goto-char (point-min)) (forward-line 1) (point))
                                            (save-excursion (goto-char (point-min)) (forward-line 3) (point)))
                         (let ((region (replace-regexp-in-string \"\\n\" \"|\" (buffer-substring-no-properties (point-min) (point-max)))))
                           (lsp-format-buffer)
                           (list region (replace-regexp-in-string \"\\n\" \"|\" (buffer-substring-no-properties (point-min) (point-max)))))))
                   (svlsp-test/close-file buf))))
           (delete-directory dir t)))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "(\"module fmt_m;|  WIRE A;|  WIRE B;|endmodule|\" \"MODULE FMT_M;|  WIRE A;|  WIRE B;|ENDMODULE|\")"
