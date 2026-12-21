#pragma once
// What a project's rules file and a file's comments do to its diagnostics
// before they are published (plan.md §6.50 S4, D4): overrides change any
// diagnostic's severity, or drop it ("off"); suppression comments drop them
// on a line, the next line or a region. Applied to every source, built-in
// ones included; the database keeps what the checks found.
//
//   // svlsp-disable-line <ids>
//   // svlsp-disable-next-line <ids>
//   // svlsp-disable <ids>   ...   // svlsp-enable <ids>
//
// <ids> are lint rule ids or source names (syntax, call, reference,
// import, library, lint), separated by spaces or commas; none = all.

#include "compiler/parse_record.h"
#include "lint/lint_rules.h"

#include <string>
#include <vector>

struct FilterRow {
    svfront::ParseError  diag;
    std::string source;  // as stored: 'compile', 'call', 'lint', ...
    std::string subject; // a lint row's rule id
};

// Whether filterDiagnostics can change anything for this file: overrides
// exist, or the text has a suppression comment.
bool lintFilterApplies(const LintRuleSet* rules, const std::string* text);

// `rows` with the overrides of `rules` (may be null) and the suppression
// comments of `text` (may be null) applied.
std::vector<svfront::ParseError> filterDiagnostics(const LintRuleSet* rules, const std::string& path,
                                          const std::string* text, std::vector<FilterRow> rows);

// The id a diagnostic is printed and suppressed by: a lint row's rule id,
// else its source's public name.
std::string diagnosticId(const std::string& source, const std::string& subject);
