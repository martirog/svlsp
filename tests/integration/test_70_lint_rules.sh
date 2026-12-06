#!/usr/bin/env bash
# test_70_lint_rules.sh -- plan.md §6.50 through lsp-mode: a project's
# .svlsp-lint.json rules show as diagnostics. A declaration rule flags one
# of two classes (S1); a rules file edited on disk is picked up with no
# restart, here adding the begin/end text rule (S1, S2); a rule that
# doesn't load is an error on the rules file; a call rule (S3); and lint
# follows a typed edit (its second publish). A suppression comment and an
# override silence warnings (S4), and `svlsp --lint` prints the findings
# with an exit code for CI (S5). A hint is published as a hint.
#
# Own workspace in a temp directory, as test_55_watched_files.sh.

if [ ! -x "${SVLSP_BIN}" ]; then
    for name in \
        "S1: a declaration rule flags the class not named *_c" \
        "S1/S2: an edited rules file adds the begin/end warnings live" \
        "a rule that doesn't load is an error on the rules file" \
        "S3: a call rule flags a deprecated call" \
        "lint follows a typed edit" \
        "S4: svlsp-disable-next-line silences the rule on the next line" \
        "S4: an override turns a warning off, live" \
        "S5: svlsp --lint prints the project's findings and fails on an error" \
        "an override to hint publishes a hint, not an error"
    do
        skip_test "$name" "svlsp binary not found at ${SVLSP_BIN}"
    done
    return
fi

section "lint rules (plan.md §6.50)"

LR_WORK="$(mktemp -d /tmp/svlsp-lint.XXXXXX)"
LR_USE="${LR_WORK}/use.sv"
cat > "${LR_USE}" <<'EOF'
class Driver;
  function void f(int a);
    if (a) $display("x");
    set_config_int("a", "b", 1);
  endfunction
  function void set_config_int(string a, string b, int c); endfunction
endclass
class monitor_c;
endclass
EOF
printf '{\n  "files": ["use.sv"]\n}\n' > "${LR_WORK}/.svlsp.json"
LR_RULE_CLASS='{ "id": "class-name", "match": "declaration", "kind": "Class", "name": "^(?!.*_c$)", "message": "class {name} should end in _c" }'
LR_RULE_BEGIN='{ "id": "begin-end", "match": "text", "pattern": "\\b(?:(?:if|for|foreach|while|repeat)\\s*\\(|forever\\b|else\\b(?!\\s*(?:if\\b|\\$)))(?!.*(?:\\bbegin\\s*(?::\\s*\\w+\\s*)?|\\{)\\s*$)", "message": "use begin ... end here" }'
LR_RULE_CALL='{ "id": "no-set-config", "match": "call", "name": "^set_config_", "severity": "error", "message": "{name} is deprecated" }'
printf '{ "rules": [ %s ] }\n' "${LR_RULE_CLASS}" > "${LR_WORK}/.svlsp-lint.json"

# lr_wait <file> <list of messages, as an elisp list of regexps> -- t once
# every one is a diagnostic of <file> (10 s at most), else what there is.
lr_wait() {
    echo "(let ((deadline (+ (float-time) 10)) ok msgs)
       (while (and (not ok) (< (float-time) deadline))
         (setq msgs (with-current-buffer (get-file-buffer \"${LR_USE}\")
                      (mapcar (lambda (d) (format \"%d:%s\" (1+ (lsp:position-line (lsp:range-start (lsp:diagnostic-range d))))
                                                  (lsp:diagnostic-message d)))
                              (gethash (lsp--fix-path-casing \"$1\") (lsp-diagnostics t)))))
         (setq ok (seq-every-p (lambda (re) (seq-some (lambda (m) (string-match-p re m)) msgs)) $2))
         (unless ok (sit-for 0.3)))
       (if ok t (format \"diagnostics: %S\" msgs)))"
}

# Tells the server the rules file changed, as a file watcher would.
LR_NOTIFY="(with-current-buffer (get-file-buffer \"${LR_USE}\")
             (lsp-notify \"workspace/didChangeWatchedFiles\"
                         (list :changes (vector (list :uri (lsp--path-to-uri \"${LR_WORK}/.svlsp-lint.json\")
                                                      :type 2))))
             (sit-for 1)
             (let ((lsp-response-timeout 30))
               (lsp-request \"workspace/executeCommand\" (list :command \"svlsp.waitForIndexing\")))
             t)"

run_test "S1: a declaration rule flags the class not named *_c" \
    "(condition-case err
       (progn
         (lsp-workspace-folders-add \"${LR_WORK}\")
         (let ((buf (find-file-noselect \"${LR_USE}\")))
           (with-current-buffer buf (normal-mode) (lsp))
           (if (not (with-current-buffer buf (svlsp-test/wait-for-lsp 30)))
               \"no initialized workspace\"
             (with-current-buffer buf
               (let ((lsp-response-timeout 30))
                 (lsp-request \"workspace/executeCommand\" (list :command \"svlsp.waitForIndexing\"))))
             (let ((r $(lr_wait "${LR_USE}" "'(\"^1:class Driver should end in _c\")")))
               (if (and (eq r t)
                        (not (seq-some (lambda (d) (string-match-p \"monitor_c\" (lsp:diagnostic-message d)))
                                       (with-current-buffer buf
                                         (gethash (lsp--fix-path-casing \"${LR_USE}\") (lsp-diagnostics t))))))
                   t r)))))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

printf '{ "rules": [ %s, %s ] }\n' "${LR_RULE_CLASS}" "${LR_RULE_BEGIN}" > "${LR_WORK}/.svlsp-lint.json"
run_test "S1/S2: an edited rules file adds the begin/end warnings live" \
    "(condition-case err
       (progn ${LR_NOTIFY}
         $(lr_wait "${LR_USE}" "'(\"^1:class Driver\" \"^3:use begin ... end here\")"))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

printf '{ "rules": [ %s, %s,\n  { "id": "bad", "match": "text", "pattern": "(", "message": "m" } ] }\n' \
    "${LR_RULE_CLASS}" "${LR_RULE_CALL}" > "${LR_WORK}/.svlsp-lint.json"
run_test "a rule that doesn't load is an error on the rules file" \
    "(condition-case err
       (progn ${LR_NOTIFY}
         $(lr_wait "${LR_WORK}/.svlsp-lint.json" "'(\"^2:lint rules: rule 'bad': .pattern.: bad regex\")"))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

run_test "S3: a call rule flags a deprecated call" \
    "(condition-case err
       (let ((r $(lr_wait "${LR_USE}" "'(\"^4:set_config_int is deprecated\")")))
         (if (and (eq r t)
                  (not (seq-some (lambda (d) (string-match-p \"begin\" (lsp:diagnostic-message d)))
                                 (with-current-buffer (get-file-buffer \"${LR_USE}\")
                                   (gethash (lsp--fix-path-casing \"${LR_USE}\") (lsp-diagnostics t))))))
             t r))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

run_test "lint follows a typed edit" \
    "(condition-case err
       (with-current-buffer (get-file-buffer \"${LR_USE}\")
         (goto-char (point-max))
         (insert \"class Scoreboard;\\nendclass\\n\")
         (lsp-on-change (point-min) (point-max) 0)
         $(lr_wait "${LR_USE}" "'(\"^1:class Driver\" \"^10:class Scoreboard should end in _c\")"))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

# lr_wait_without <file> <regexps present> <regexps absent>: as lr_wait,
# and none of the absent ones is there.
lr_wait_without() {
    echo "(let ((deadline (+ (float-time) 10)) ok msgs)
       (while (and (not ok) (< (float-time) deadline))
         (setq msgs (with-current-buffer (get-file-buffer \"${LR_USE}\")
                      (mapcar (lambda (d) (format \"%d:%s\" (1+ (lsp:position-line (lsp:range-start (lsp:diagnostic-range d))))
                                                  (lsp:diagnostic-message d)))
                              (gethash (lsp--fix-path-casing \"$1\") (lsp-diagnostics t)))))
         (setq ok (and (seq-every-p (lambda (re) (seq-some (lambda (m) (string-match-p re m)) msgs)) $2)
                       (not (seq-some (lambda (re) (seq-some (lambda (m) (string-match-p re m)) msgs)) $3))))
         (unless ok (sit-for 0.3)))
       (if ok t (format \"diagnostics: %S\" msgs)))"
}

run_test "S4: svlsp-disable-next-line silences the rule on the next line" \
    "(condition-case err
       (with-current-buffer (get-file-buffer \"${LR_USE}\")
         (goto-char (point-max))
         (insert \"// svlsp-disable-next-line class-name\\nclass Quiet;\\nendclass\\nclass Loud;\\nendclass\\n\")
         (lsp-on-change (point-min) (point-max) 0)
         $(lr_wait_without "${LR_USE}" "'(\"^15:class Loud should end in _c\")" "'(\"Quiet\")"))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

printf '{ "rules": [ %s, %s ],\n  "overrides": [ { "rule": "class-name", "message": "Driver", "severity": "off" } ] }\n' \
    "${LR_RULE_CLASS}" "${LR_RULE_CALL}" > "${LR_WORK}/.svlsp-lint.json"
run_test "S4: an override turns a warning off, live" \
    "(condition-case err
       (progn ${LR_NOTIFY}
         $(lr_wait_without "${LR_USE}" "'(\"^15:class Loud\" \"^4:set_config_int\")" "'(\"Driver\")"))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "t"

run_test "S5: svlsp --lint prints the project's findings and fails on an error" \
    "(condition-case err
       (with-temp-buffer
         (let ((rc (call-process \"${SVLSP_BIN}\" nil (list t nil) nil \"--lint\" \"${LR_WORK}/.svlsp.json\")))
           (format \"%d|%s\" rc (string-trim (buffer-string)))))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "\"1|${LR_USE}:4:5: error: set_config_int is deprecated [no-set-config]\""

printf '{ "rules": [ %s ],\n  "overrides": [ { "rule": "class-name", "severity": "hint" } ] }\n' \
    "${LR_RULE_CLASS}" > "${LR_WORK}/.svlsp-lint.json"
run_test "an override to hint publishes a hint, not an error" \
    "(condition-case err
       (progn ${LR_NOTIFY}
         (let ((r $(lr_wait "${LR_USE}" "'(\"^15:class Loud\")")))
           (if (not (eq r t)) r
             (let ((d (seq-find (lambda (d) (string-match-p \"Loud\" (lsp:diagnostic-message d)))
                                (with-current-buffer (get-file-buffer \"${LR_USE}\")
                                  (gethash (lsp--fix-path-casing \"${LR_USE}\") (lsp-diagnostics t))))))
               (lsp:diagnostic-severity? d)))))
     (error (format \"elisp-error: %s\" (error-message-string err))))" \
    "4"

_emacs_eval "(progn
  (let ((buf (get-file-buffer \"${LR_USE}\")))
    (when buf (with-current-buffer buf (set-buffer-modified-p nil)) (kill-buffer buf)))
  (ignore-errors (lsp-workspace-folders-remove \"${LR_WORK}\"))
  t)" >/dev/null
rm -rf "${LR_WORK}"
