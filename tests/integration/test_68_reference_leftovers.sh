#!/usr/bin/env bash
# test_68_reference_leftovers.sh — plan.md §6.48 through lsp-mode:
#   S1 a declared-type warning's range covers the type's name;
#   S2 names in #(...) and casts may be values: a value parameter is fine,
#      a name nothing declares is a Warning;
#   S3 removing a declaration in one buffer re-flags another open file at
#      once, without saving or editing it;
#   S4 initializationOptions.svlsp.debounceMs sets the quiet period before
#      a change's compile.
#
# Fixtures: fixtures/typeref_proj/ (.svlsp.f), as test_52. Positions are
# 0-based.

TREF_DIR="${SVLSP_ROOT}/tests/integration/fixtures/typeref_proj"
TREF_USE="${TREF_DIR}/tref_use.sv"
TREF_ARGS="${TREF_DIR}/tref_args.sv"
TREF_PKG="${TREF_DIR}/tref_pkg.sv"

section "§6.21 leftovers: ranges, #(...) and casts, re-flagging at once (plan.md §6.48)"

# Waits up to SECS for BUF's diagnostic count to satisfy PRED.
WAIT_DIAGS="(lambda (buf pred secs)
              (let ((deadline (+ (float-time) secs)))
                (while (and (not (funcall pred (with-current-buffer buf
                                                 (length (lsp--get-buffer-diagnostics)))))
                            (< (float-time) deadline))
                  (sit-for 0.1))))"

# line:char-endchar:message of each of the current buffer's diagnostics.
DIAGS="(mapconcat
         (lambda (d)
           (let* ((range (lsp:diagnostic-range d))
                  (start (lsp:range-start range))
                  (end (lsp:range-end range)))
             (format \"%s:%s-%s:%s\" (lsp:position-line start) (lsp:position-character start)
                     (lsp:position-character end) (lsp:diagnostic-message d))))
         (sort (lsp--get-buffer-diagnostics)
               (lambda (a b) (< (lsp:position-line (lsp:range-start (lsp:diagnostic-range a)))
                                (lsp:position-line (lsp:range-start (lsp:diagnostic-range b))))))
         \" | \")"

run_test "S1: the warning covers the type's name" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${TREF_USE}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (funcall ${WAIT_DIAGS} buf (lambda (n) (>= n 1)) 15)
                     (sit-for 0.5)
                     (with-current-buffer buf ${DIAGS}))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"6:2-14:unknown type 'tref_missing'\""

# The open's compile is a cache hit, published at once -- in the same chunk
# as wait-for-lsp's synchronous svlsp.waitForIndexing reply, where lsp-mode
# drops it. A no-op edit republishes after the debounce.
run_test "S2: #(...) and cast names may be values; unknown ones are flagged" \
    "(condition-case err
       (let* ((buf (svlsp-test/open-file \"${TREF_ARGS}\"))
              (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
              (got (when ok
                     (with-current-buffer buf
                       (goto-char (point-max)) (insert \" \") (delete-char -1))
                     (funcall ${WAIT_DIAGS} buf (lambda (n) (>= n 2)) 15)
                     (sit-for 0.5)
                     (with-current-buffer buf ${DIAGS}))))
         (svlsp-test/close-file buf)
         got)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"7:13-22:unknown type or parameter 'tref_nope' | 9:36-46:unknown type or parameter 'tref_bad_w'\""

# The package loses tref_item in its buffer (unsaved): tref_use.sv, open
# and untouched, gets tref_ok's warning too. Putting it back clears it, and
# leaves the DB as the files on disk say.
run_test "S3: a declaration removed in one buffer re-flags another open file at once" \
    "(condition-case err
       (let* ((use (svlsp-test/open-file \"${TREF_USE}\"))
              (ok  (with-current-buffer use (svlsp-test/wait-for-lsp 15)))
              (pkg (svlsp-test/open-file \"${TREF_PKG}\"))
              result)
         (when ok
           (funcall ${WAIT_DIAGS} use (lambda (n) (= n 1)) 15)
           (with-current-buffer pkg
             (goto-char (point-min))
             (search-forward \"  class tref_item; endclass\")
             (replace-match \"  // removed\"))
           (funcall ${WAIT_DIAGS} use (lambda (n) (= n 2)) 15)
           (setq result (with-current-buffer use (length (lsp--get-buffer-diagnostics))))
           (with-current-buffer pkg
             (goto-char (point-min))
             (search-forward \"  // removed\")
             (replace-match \"  class tref_item; endclass\"))
           (funcall ${WAIT_DIAGS} use (lambda (n) (= n 1)) 15)
           (setq result (list result (with-current-buffer use
                                       (length (lsp--get-buffer-diagnostics))))))
         (svlsp-test/close-file pkg)
         (svlsp-test/close-file use)
         result)
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "(2 1)"

# S4: own workspace in a temp directory (as test_60), so its server starts
# with debounceMs 3000. lsp-mode may hold a full-sync didChange up to 1 s;
# 1.5 s after the edit the error isn't published yet, and it is within 10.
if [ ! -x "${SVLSP_BIN}" ]; then
    skip_test "S4: debounceMs sets the quiet period before a change's compile" \
        "svlsp binary not found at ${SVLSP_BIN}"
    return
fi

DB_WORK="$(mktemp -d /tmp/svlsp-debounce.XXXXXX)"
printf 'module db_m;\n  int a;\nendmodule\n' > "${DB_WORK}/db.sv"
printf '{\n  "files": ["db.sv"],\n  "database": ":memory:"\n}\n' > "${DB_WORK}/.svlsp.json"
DB_FILE="${DB_WORK}/db.sv"

run_test "S4: debounceMs sets the quiet period before a change's compile" \
    "(condition-case err
       (progn
         (lsp-workspace-folders-add \"${DB_WORK}\")
         (let ((buf (find-file-noselect \"${DB_FILE}\"))
               (svlsp-test/initialization-options (list :svlsp (list :debounceMs 3000))))
           (with-current-buffer buf (normal-mode) (lsp))
           (if (not (with-current-buffer buf (svlsp-test/wait-for-lsp 60)))
               \"no initialized workspace\"
             (funcall ${WAIT_DIAGS} buf (lambda (n) (= n 0)) 10)
             (sit-for 1)
             (with-current-buffer buf
               (goto-char (point-min))
               (search-forward \"int a;\")
               (replace-match \"int a\"))
             (let ((start (float-time)) early late)
               (funcall ${WAIT_DIAGS} buf (lambda (n) (>= n 1)) 1.5)
               (setq early (with-current-buffer buf (length (lsp--get-buffer-diagnostics))))
               (funcall ${WAIT_DIAGS} buf (lambda (n) (>= n 1)) 10)
               (setq late (with-current-buffer buf (length (lsp--get-buffer-diagnostics))))
               (list early (> late 0) (>= (- (float-time) start) 3))))))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "(0 t t)"

_emacs_eval "(progn
  (let ((buf (get-file-buffer \"${DB_FILE}\")))
    (when buf (with-current-buffer buf (set-buffer-modified-p nil)) (kill-buffer buf)))
  (ignore-errors (lsp-workspace-folders-remove \"${DB_WORK}\"))
  t)" >/dev/null
rm -rf "${DB_WORK}"
