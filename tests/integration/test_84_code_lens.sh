#!/usr/bin/env bash
# test_84_code_lens.sh — code lenses (plan.md §6.64): subclass and
# override counts only in a project whose .svlsp.json says "codeLens":
# true; a lens's command, with no client handler, goes to the first
# subclass (window/showDocument).
#
# Scratch temp directories outside SVLSP_ROOT: their own workspaces.
# Removed at the end.

section "code lens (textDocument/codeLens, plan.md §6.64)"

if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "code lens: only with codeLens on; a click goes to the subclass" \
        "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

# (titles with the key on, titles with it off, the line point is on after
# running the class lens's command)
run_test "code lens: only with codeLens on; a click goes to the subclass" \
    "(condition-case err
       (let ((lens-titles
              (lambda (on)
                (let* ((dir (make-temp-file \"svlsp_lens_test_\" t))
                       (top (expand-file-name \"cl_top.sv\" dir)))
                  (unwind-protect
                      (progn
                        (with-temp-file (expand-file-name \".svlsp.json\" dir)
                          (insert (format \"{\\\"files\\\": [\\\"cl_top.sv\\\"], \\\"codeLens\\\": %s}\" (if on \"true\" \"false\"))))
                        (with-temp-file top
                          (insert \"class clx_base;\\n  virtual function void run(); endfunction\\nendclass\\n\"
                                  \"class clx_sub extends clx_base;\\n  function void run(); endfunction\\nendclass\\n\"))
                        (let* ((buf (svlsp-test/open-file top))
                               (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15))))
                          (prog1
                              (when ok
                                (with-current-buffer buf
                                  (let ((lenses (lsp-request \"textDocument/codeLens\"
                                                             (list :textDocument (lsp--text-document-identifier))))
                                        (line nil))
                                    (when on
                                      (goto-char (point-min))
                                      (lsp--execute-command (lsp:code-lens-command? (elt lenses 0)))
                                      (let ((deadline (+ (float-time) 5)))
                                        (while (and (= (line-number-at-pos) 1) (< (float-time) deadline))
                                          (sit-for 0.1)))
                                      (setq line (line-number-at-pos)))
                                    (list (mapcar (lambda (l) (lsp:command-title (lsp:code-lens-command? l))) lenses)
                                          line))))
                            (svlsp-test/close-file buf))))
                    (delete-directory dir t))))))
         (list (funcall lens-titles t) (funcall lens-titles nil)))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "(((\"1 subclass\" \"overridden in 1\") 4) (nil nil))"
