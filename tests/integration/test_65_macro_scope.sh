#!/usr/bin/env bash
# test_65_macro_scope.sh -- plan.md §6.43: a project is one compilation unit,
# in the config's file order (IEEE 1800-2017 3.12.1 a, 5.6.4, 22.5.1). A
# macro defined in an earlier file is defined in every later one, with no
# `include of the file that defines it: use.sv uses `MO_INFO, which only
# defs.sv (listed before it) defines, inside a package. It is clean, and
# go-to-definition on the use opens that define. early.sv, listed before
# defs.sv, still gets "undefined macro": it is compiled before the define.
#
# Own workspace in a temp directory, as test_63_preinclude.sh.

if [ ! -x "${SVLSP_BIN}" ]; then
    for name in \
        "a macro an earlier file defines is not an error in a later one" \
        "definition on the use opens the earlier file's define" \
        "a file before the define still reports it undefined"
    do
        skip_test "$name" "svlsp binary not found at ${SVLSP_BIN}"
    done
    return
fi

section "one macro scope for the project, in file order (plan.md §6.43)"

MO_WORK="$(mktemp -d /tmp/svlsp-macro-order.XXXXXX)"
printf 'module mo_early;\n  initial `MO_INFO("early");\nendmodule\n' > "${MO_WORK}/early.sv"
printf 'package mo_pkg;\n  `define MO_INFO(m) $display(m)\nendpackage\n' > "${MO_WORK}/defs.sv"
printf 'module mo_use;\n  initial `MO_INFO("hi");\nendmodule\n' > "${MO_WORK}/use.sv"
printf '{\n  "files": ["early.sv", "defs.sv", "use.sv"]\n}\n' > "${MO_WORK}/.svlsp.json"
MO_USE="${MO_WORK}/use.sv"
MO_EARLY="${MO_WORK}/early.sv"

# The diagnostics of FILE once the project is indexed: "clean" or the messages.
mo_diags() {
printf '%s' "(condition-case err
   (let ((buf (find-file-noselect \"$1\")))
     (with-current-buffer buf (normal-mode) (lsp))
     (if (not (with-current-buffer buf (svlsp-test/wait-for-lsp 30)))
         \"no initialized workspace\"
       (with-current-buffer buf
         (let ((lsp-response-timeout 30))
           (lsp-request \"workspace/executeCommand\" (list :command \"svlsp.waitForIndexing\")))
         (sit-for 1)
         (let ((msgs (mapcar #'lsp:diagnostic-message
                             (gethash (lsp--fix-path-casing \"$1\") (lsp-diagnostics t)))))
           (if msgs (format \"%S\" msgs) \"clean\")))))
 (error (format \"elisp-error: %s\" (error-message-string err))))"
}

_emacs_eval "(progn (lsp-workspace-folders-add \"${MO_WORK}\") t)" >/dev/null

run_test "a macro an earlier file defines is not an error in a later one" \
    "$(mo_diags "${MO_USE}")" \
    '"clean"'

run_test "definition on the use opens the earlier file's define" \
    "(condition-case err
       (let ((locs (with-current-buffer (get-file-buffer \"${MO_USE}\")
                     (lsp-request \"textDocument/definition\"
                                  (list :textDocument (list :uri (lsp--buffer-uri))
                                        :position (list :line 1 :character 12))))))
         (let ((loc (if (vectorp locs) (and (> (length locs) 0) (aref locs 0))
                      (if (and (listp locs) (not (hash-table-p locs))) (car locs) locs))))
           (if loc
               (format \"%s %d\" (file-name-nondirectory (lsp--uri-to-path (gethash \"uri\" loc)))
                       (gethash \"line\" (gethash \"start\" (gethash \"range\" loc))))
             \"no location\")))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    '"defs.sv 1"'

run_test "a file before the define still reports it undefined" \
    "(let ((r $(mo_diags "${MO_EARLY}")))
       (if (and (stringp r) (string-match-p \"undefined macro .MO_INFO\" r)) t r))" \
    't'

_emacs_eval "(progn
  (dolist (f (list \"${MO_USE}\" \"${MO_EARLY}\"))
    (let ((buf (get-file-buffer f)))
      (when buf (with-current-buffer buf (set-buffer-modified-p nil)) (kill-buffer buf))))
  (ignore-errors (lsp-workspace-folders-remove \"${MO_WORK}\"))
  t)" >/dev/null
rm -rf "${MO_WORK}"
