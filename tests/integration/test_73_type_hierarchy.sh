#!/usr/bin/env bash
# test_73_type_hierarchy.sh — type hierarchy through lsp-mode (plan.md
# §6.53): lsp-treemacs's pre-3.17 textDocument/typeHierarchy (children and
# parents), the standard prepare + supertypes, and
# lsp-treemacs-type-hierarchy rendering its buffer (lsp-treemacs loaded
# from ~/.emacs.d/elpa when it is there; the test Emacs doesn't install it).
#
# Fixture: fixtures/type_hier.sv. Positions are 0-based.

THY_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/type_hier.sv"

section "type hierarchy (plan.md §6.53)"

# Sorted names of the KEY (:children / :parents) of the old request's item
# at LINE:CHAR in DIRECTION.
THY_OLD="(lambda (line char direction key)
           (let ((item (lsp-request \"textDocument/typeHierarchy\"
                                    (list :textDocument (list :uri (lsp--buffer-uri))
                                          :position (list :line line :character char)
                                          :direction direction :resolve 1))))
             (mapconcat #'identity
                        (sort (mapcar (lambda (i) (gethash \"name\" i))
                                      (append (gethash key item) nil))
                              #'string<)
                        \" \")))"

if [ ! -x "${SVLSP_BIN}" ]; then
    for name in "old request: children" "old request: parents" \
                "standard: prepare and supertypes" "lsp-treemacs-type-hierarchy renders"; do
        skip_test "$name" "svlsp binary not found at ${SVLSP_BIN}"
    done
    return
fi

run_test "old request: children" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${THY_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf (funcall ${THY_OLD} 5 6 0 \"children\")))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"thy_leaf1 thy_leaf2\""

run_test "old request: parents" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${THY_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok (with-current-buffer buf (funcall ${THY_OLD} 5 6 1 \"parents\")))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"thy_base thy_if\""

run_test "standard: prepare and supertypes" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${THY_FIXTURE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (let* ((items (lsp-request \"textDocument/prepareTypeHierarchy\"
                                                  (list :textDocument (list :uri (lsp--buffer-uri))
                                                        :position (list :line 7 :character 25))))
                              (item (elt items 0))
                              (supers (lsp-request \"typeHierarchy/supertypes\" (list :item item))))
                         (format \"%s <- %s\" (gethash \"name\" item)
                                 (mapconcat (lambda (i) (gethash \"name\" i)) supers \" \")))))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"thy_mid <- thy_base thy_if\""

THY_TREEMACS="$(ls -d "${HOME}"/.emacs.d/elpa/lsp-treemacs-* 2>/dev/null | head -1)"
if [ -z "${THY_TREEMACS}" ]; then
    skip_test "lsp-treemacs-type-hierarchy renders" "lsp-treemacs not in ~/.emacs.d/elpa"
    return
fi

run_test "lsp-treemacs-type-hierarchy renders" \
    "(condition-case err
       (progn
         (dolist (pkg '(\"treemacs\" \"lsp-treemacs\" \"cfrs\" \"pfuture\" \"hydra\" \"ace-window\"
                        \"avy\" \"posframe\"))
           (dolist (dir (file-expand-wildcards
                         (expand-file-name (concat pkg \"-[0-9]*\") \"~/.emacs.d/elpa\")))
             (when (file-directory-p dir) (add-to-list 'load-path dir t))))
         (require 'lsp-treemacs)
         (let* ((buf (svlsp-test/open-file \"${THY_FIXTURE}\"))
                (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
                got)
           (when ok
             (with-current-buffer buf
               (goto-char (point-min))
               (search-forward \"class thy_mid\")
               (backward-char 2)
               (save-window-excursion
                 (lsp-treemacs-type-hierarchy 0)
                 (sit-for 0.5)
                 (setq got (with-current-buffer \"*lsp-treemacs-call-hierarchy*\"
                             (and (string-match-p \"thy_mid\" (buffer-string)) t))))))
           (ignore-errors (kill-buffer \"*lsp-treemacs-call-hierarchy*\"))
           (svlsp-test/close-file buf)
           got))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"
