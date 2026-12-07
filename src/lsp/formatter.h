#pragma once

#include <lsp/messages.h>
#include <string>
#include <variant>
#include <vector>

// Formatting through the project's external formatter (plan.md §6.65):
// `formatter.command` from .svlsp.json runs with the document on stdin;
// its stdout is the formatted text. svlsp has no formatter of its own (D1).

struct ProcessResult {
    int         exitCode{-1}; // -1: didn't start or was killed
    bool        timedOut{false};
    std::string out, err;
    std::string startError;   // why it didn't start, "" if it did
};

// Runs `argv` (argv[0] looked up in PATH) in directory `cwd` ("" = ours)
// with `input` on stdin; kills it after `timeoutMs`.
ProcessResult runProcess(const std::vector<std::string>& argv, const std::string& cwd,
                         const std::string& input, int timeoutMs);

// The edits taking `before` to `after`, line by line (D2): unchanged lines
// keep their place, so markers and the cursor stay put. Each edit replaces
// whole lines.
lsp::Array<lsp::TextEdit> lineDiffEdits(const std::string& before, const std::string& after);

class FormattingProvider {
public:
    // The edits, or the message saying why there are none to give. A
    // range (0-based lines, inclusive) needs `rangeArgs`; their
    // {startLine}/{endLine} become the 1-based lines.
    static std::variant<lsp::Array<lsp::TextEdit>, std::string> format(
        const std::string& text, const std::vector<std::string>& command,
        const std::vector<std::string>& rangeArgs, const std::string& cwd,
        std::optional<std::pair<unsigned, unsigned>> lines, int timeoutMs = 5000);
};
