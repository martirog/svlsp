#pragma once
// Evaluates a file's lint rules (plan.md §6.50) over what the database holds
// for it -- its symbol rows, its unit's stored calls and type references --
// and its text. Pure: no database, no parse tree; the caller reads and
// writes.

#include "compiler/parse_record.h"
#include "lint/lint_rules.h"

#include <string>
#include <vector>

struct LintRow {
    std::string name, kind, scope, detail;
    int line{0}, col{0}, endLine{0};
};

struct LintRef { // a call or a type reference
    std::string name, qualifier;
    int line{0}, col{0};
};

struct LintInput {
    std::string path;                 // absolute
    const std::string* text{nullptr}; // for text rules; null skips them
    std::vector<LintRow> rows;        // the file's symbol rows
    std::vector<LintRef> calls;       // its unit's calls in this file
    std::vector<LintRef> types;       // its unit's type references in this file
};

struct LintFinding {
    svfront::ParseError  diag;   // line 1-based, severity, endColumn
    std::string ruleId;
};

struct LintStats {
    double textMs{0};
    bool   textStopped{false}; // the text rules hit the per-file limit
};

// The per-file time limit of the text rules (plan.md §6.50 S2), and the
// longest line they read.
inline constexpr double kLintTextBudgetMs = 50.0;
inline constexpr size_t kLintMaxLine = 4096;

// The rules of `set` that apply to `in.path`, evaluated. Findings are in
// file order.
std::vector<LintFinding> lintFile(const LintRuleSet& set, const LintInput& in,
                                  LintStats* stats = nullptr);

// Whether any rule of `set` applies to `path` (a cheap test before reading
// anything for it).
bool lintWanted(const LintRuleSet& set, const std::string& path);

// `message` with {name}, {kind}, {type}, {scope}, {match} and {1}..{9}
// replaced.
std::string expandLintMessage(const std::string& message, const std::string& name,
                              const std::string& kind, const std::string& type,
                              const std::string& scope, const std::smatch* m);
