#!/usr/bin/env bash
# test_66_scope_completion.sh -- plan.md §6.44: completion after `::`
# through the real JSON-RPC/LSP layer.
#
# Fixture: scope_completion.sv. Each case types a line over a `// @name`
# marker in the open buffer (a real didChange), asks for completion at the
# end of it, then puts the marker line back. The symbols come from the
# fixture's clean compile, and the request reads the edited text.
#   - `sc_pkg::` offers the package's own items;
#   - `ScFactory::` from outside the class offers statics only, and no
#     `local` one;
#   - `ScFactory::get().` completes the class's members (S4);
#   - a `:`-triggered request on a ternary returns nothing (S3);
#   - `function void ScFactory::` offers the class's own function
#     prototypes, the one without a body first, no task (S5);
#   - `sc_comp::type_id::create("c", null).` completes sc_comp (S6);
#   - `rsp.` in an `sc_driver #(sc_item)` subclass completes sc_item:
#     `type RSP = REQ` follows REQ's binding (plan.md §6.45 S1);
#   - hover on `create` after `sc_comp::type_id::` shows `sc_comp` and
#     `with T = sc_comp` (§6.45 S3).

SV_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/scope_completion.sv"

SC_TESTS=(
    "pkg:: offers the package's own items"
    "C:: outside the class offers statics only"
    "C::get(). completes the class's members"
    "a ':'-triggered request on a ternary returns nothing"
    "function void C:: offers the class's own function prototypes"
    "C::type_id::create(...). completes C's members"
    "rsp. follows type RSP = REQ's binding"
    "hover on type_id::create shows the bound type"
)

if [ ! -x "${SVLSP_BIN}" ]; then
    for name in "${SC_TESTS[@]}"; do
        skip_test "$name" "svlsp binary not found at ${SVLSP_BIN}"
    done
    return
fi

section "completion after :: (plan.md §6.44)"

# (sc-complete MARKER TYPED &optional TRIGGER): the completion labels, in
# the server's sortText order, after replacing the MARKER line with TYPED.
# TRIGGER is a trigger character: the request is sent as triggerKind 2.
# Returns the symbol `none` for a null result.
_emacs_eval "(progn
  (defvar sc-buf nil)
  (defun sc-labels (result)
    (let ((items (if (hash-table-p result) (gethash \"items\" result) result)))
      (when (vectorp items) (setq items (append items nil)))
      (if (null items)
          'none
        (mapcar (lambda (i) (gethash \"label\" i))
                (sort items (lambda (a b)
                              (string< (or (gethash \"sortText\" a) (gethash \"label\" a))
                                       (or (gethash \"sortText\" b) (gethash \"label\" b)))))))))
  (defun sc-request (trigger)
    (lsp-request \"textDocument/completion\"
                 (list :textDocument (list :uri (lsp--buffer-uri))
                       :position (list :line (1- (line-number-at-pos))
                                       :character (- (point) (line-beginning-position)))
                       :context (if trigger
                                    (list :triggerKind 2 :triggerCharacter trigger)
                                  (list :triggerKind 1)))))
  (defun sc-complete (marker typed &optional trigger)
    (with-current-buffer sc-buf
      (goto-char (point-min))
      (search-forward marker)
      (let ((beg (copy-marker (line-beginning-position)))
            (orig (buffer-substring (line-beginning-position) (line-end-position))))
        (delete-region beg (line-end-position))
        (insert typed)
        (sit-for 0.5)
        (unwind-protect
            (sc-labels (sc-request trigger))
          (goto-char beg)
          (delete-region beg (line-end-position))
          (insert orig)
          (set-buffer-modified-p nil)
          (sit-for 0.5)))))
  (defun sc-hover (marker typed word)
    (with-current-buffer sc-buf
      (goto-char (point-min))
      (search-forward marker)
      (let ((beg (copy-marker (line-beginning-position)))
            (orig (buffer-substring (line-beginning-position) (line-end-position))))
        (delete-region beg (line-end-position))
        (insert typed)
        (sit-for 0.5)
        (unwind-protect
            (progn
              (goto-char beg)
              (search-forward word (line-end-position))
              (goto-char (match-beginning 0))
              (let ((r (lsp-request \"textDocument/hover\"
                                    (list :textDocument (list :uri (lsp--buffer-uri))
                                          :position (list :line (1- (line-number-at-pos))
                                                          :character (- (point) (line-beginning-position)))))))
                (if r (gethash \"value\" (gethash \"contents\" r)) 'none)))
          (goto-char beg)
          (delete-region beg (line-end-position))
          (insert orig)
          (set-buffer-modified-p nil)
          (sit-for 0.5)))))
  (setq sc-buf (svlsp-test/open-file \"${SV_FIXTURE}\"))
  (with-current-buffer sc-buf (svlsp-test/wait-for-lsp 15)))" >/dev/null

# sc_check MARKER TYPED TRIGGER LISP-CHECK: t when LISP-CHECK holds of the
# labels `l`, else the labels themselves.
sc_check() {
    printf '%s' "(condition-case err
       (let ((l (sc-complete \"$1\" \"$2\" $3)))
         (if (and (listp l) $4) t l))
     (error (format \"elisp-error: %s\" (error-message-string err))))"
}

run_test "${SC_TESTS[0]}" \
    "$(sc_check '// @tb' '    x = sc_pkg::' nil \
        '(member "sc_helper" l) (member "sc_pkg_var" l) (member "ScFactory" l)
         (not (member "sc_component" l))')" \
    't'

run_test "${SC_TESTS[1]}" \
    "$(sc_check '// @tb' '    x = ScFactory::' nil \
        '(member "sc_static_count" l) (member "get" l)
         (not (member "sc_inst_field" l)) (not (member "sc_method" l))
         (not (member "sc_local_static" l))')" \
    't'

run_test "${SC_TESTS[2]}" \
    "$(sc_check '// @tb' '    x = ScFactory::get().' nil \
        '(member "sc_inst_field" l) (member "sc_method" l)
         (not (member "sc_helper" l))')" \
    't'

run_test "${SC_TESTS[3]}" \
    "(condition-case err
       (sc-complete \"// @tb\" \"    x = x ? 1 :\" \":\")
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    'none'

run_test "${SC_TESTS[4]}" \
    "$(sc_check '// @oob' '  function void ScFactory::' nil \
        '(equal (car l) "sc_body_todo") (member "sc_body_done" l)
         (not (member "sc_run" l)) (not (member "sc_helper" l))')" \
    't'

run_test "${SC_TESTS[5]}" \
    "$(sc_check '// @tb' '    c = sc_comp::type_id::create(\"c\", null).' nil \
        '(member "comp_field" l) (member "get_name" l)
         (not (member "sc_inst_field" l))')" \
    't'

run_test "${SC_TESTS[6]}" \
    "$(sc_check '// @drv' '      rsp.' nil \
        '(member "item_field" l) (member "get_name" l)')" \
    't'

run_test "${SC_TESTS[7]}" \
    "(condition-case err
       (let ((s (sc-hover \"// @tb\" \"    c = sc_comp::type_id::create(\\\"c\\\", null);\" \"create\")))
         (if (and (stringp s) (string-match-p \"\`sc_comp create(string name, sc_component parent)\`\" s)
                  (string-match-p \"with T = sc_comp\" s))
             t s))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    't'

_emacs_eval "(progn (svlsp-test/close-file sc-buf) (setq sc-buf nil) t)" >/dev/null
