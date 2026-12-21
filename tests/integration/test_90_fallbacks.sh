#!/usr/bin/env bash
# test_90_fallbacks.sh — plan.md §6.76 through lsp-mode: a built-in
# member is no same-named declaration (hover, definition, signature help);
# a name found only by its name is shown but never renamed; svlsp.refresh
# answers; a compile asks lsp-mode to refresh its code lenses.
#
# Fixture: fixtures/fallbacks.sv. Positions are 0-based.

FB_FIXTURE="${SVLSP_ROOT}/tests/integration/fixtures/fallbacks.sv"

section "fallbacks and built-ins (plan.md §6.76)"

FB_TESTS=("hover on a queue's size: built in, not fb_bag's"
          "definition on a queue's size: none"
          "hover on \$display: the system task"
          "signature help in q.insert(: its formals"
          "rename refuses a guessed h.fb_cnt"
          "hover on a guessed h.fb_cnt: the guess"
          "rename: a guessed h.fb_cnt goes with the class definition takes it to"
          "svlsp.refresh answers"
          "an edit's compile refreshes lsp-mode's code lenses")
if [ ! -x "${SVLSP_BIN}" ]; then
    for t in "${FB_TESTS[@]}"; do skip_test "$t" "svlsp binary not found at ${SVLSP_BIN}"; done
    return
fi

# (fb-at LINE CHAR BODY): BODY with `pos' bound to that position's
# textDocument/position plist, in the fixture's buffer.
FB_PRELUDE="(cl-flet ((pos (l c) (list :textDocument (list :uri (lsp--buffer-uri))
                                     :position (list :line l :character c)))
                     (hover (l c) (let ((r (lsp-request \"textDocument/hover\"
                                                         (list :textDocument (list :uri (lsp--buffer-uri))
                                                               :position (list :line l :character c)))))
                                    (if r (gethash \"value\" (gethash \"contents\" r)) \"\"))))"

fb_run() { # name, body (in the buffer, FB_PRELUDE's functions bound), expected
    run_test "$1" \
        "(condition-case err
           (let* ((buf (svlsp-test/open-file \"${FB_FIXTURE}\"))
                  (ok  (with-current-buffer buf (svlsp-test/wait-for-lsp 15)))
                  (got (when ok (with-current-buffer buf ${FB_PRELUDE} $2)))))
             (svlsp-test/close-file buf)
             got)
         (error (format \"elisp-error: %s\" (error-message-string err))))" \
        "$3"
}

fb_run "hover on a queue's size: built in, not fb_bag's" \
    "(let ((h (hover 6 10)))
       (list (and (string-match-p \"built in\" h) (string-match-p \"queue\" h) t)
             (string-match-p \"fb_bag\" h)))" \
    "(t nil)"

fb_run "definition on a queue's size: none" \
    "(let ((r (lsp-request \"textDocument/definition\" (pos 6 10))))
       (if (or (null r) (and (vectorp r) (= (length r) 0))) \"none\" (format \"%S\" r)))" \
    "\"none\""

fb_run "hover on \$display: the system task" \
    "(and (string-match-p \"System task\" (hover 6 34)) t)" \
    "t"

fb_run "signature help in q.insert(: its formals" \
    "(let* ((r (lsp-request \"textDocument/signatureHelp\" (pos 6 30)))
            (sig (aref (gethash \"signatures\" r) 0)))
       (list (gethash \"label\" sig) (gethash \"activeParameter\" sig)))" \
    "(\"insert(index, item)\" 1)"

fb_run "rename refuses a guessed h.fb_cnt" \
    "(condition-case e
         (progn (lsp-request \"textDocument/prepareRename\" (pos 7 34)) \"no error\")
       (error (if (string-match-p \"could not be resolved\" (error-message-string e))
                  \"refused\" (error-message-string e))))" \
    "\"refused\""

fb_run "hover on a guessed h.fb_cnt: the guess" \
    "(and (string-match-p \"fb_cnt\" (hover 7 34)) t)" \
    "t"

fb_run "rename: a guessed h.fb_cnt goes with the class definition takes it to" \
    "(cl-flet ((edits (l c)
                 (let ((r (lsp-request \"textDocument/rename\"
                                       (append (pos l c) (list :newName \"fb_n\"))))
                       (out nil))
                   (maphash (lambda (_uri es)
                              (seq-doseq (e es)
                                (let ((s (gethash \"start\" (gethash \"range\" e))))
                                  (push (format \"%s:%s\" (gethash \"line\" s)
                                                (gethash \"character\" s))
                                        out))))
                            (gethash \"changes\" r))
                   (sort out #'string<))))
       (let* ((def (lsp-request \"textDocument/definition\" (pos 7 34)))
              (loc (if (vectorp def) (aref def 0) def))
              (def-line (gethash \"line\" (gethash \"start\" (gethash \"range\" loc)))))
         (list def-line (edits 1 16) (edits 2 16))))" \
    "(1 (\"1:16\" \"7:34\" \"7:6\") (\"2:16\" \"7:20\"))"

fb_run "svlsp.refresh answers" \
    "(progn (lsp-request \"workspace/executeCommand\" (list :command \"svlsp.refresh\"))
            (lsp-request \"workspace/executeCommand\" (list :command \"svlsp.waitForIndexing\"))
            (and (string-match-p \"built in\" (hover 6 10)) t))" \
    "t"

fb_run "an edit's compile refreshes lsp-mode's code lenses" \
    "(let ((calls 0))
       (cl-letf* ((orig (symbol-function 'lsp--lens-on-refresh))
                  ((symbol-function 'lsp--lens-on-refresh)
                   (lambda (&rest args) (setq calls (1+ calls)) (apply orig args))))
         (save-excursion (goto-char (point-max)) (insert \"// fb edit\\n\"))
         (let ((deadline (+ (float-time) 10)))
           (while (and (= calls 0) (< (float-time) deadline)) (accept-process-output nil 0.1)))
         (set-buffer-modified-p nil)
         (> calls 0)))" \
    "t"
