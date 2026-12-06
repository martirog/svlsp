#pragma once
// Runs the lint rules over a unit's files from the database (plan.md §6.50):
// prepare (reads the DB; the caller holds its lock), evaluate (no DB), store
// (writes the DB). The server does the three in a Lint queue job, with the
// data mutex only around the first and the last; `--build-db` and `--lint`
// do them in a row.

#include "lint/lint_engine.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

class SymbolDatabase;

struct LintWork {
    std::string path;
    int64_t     fileId{-1};
    std::string text;
    std::string textHash;
    LintInput   input;
    std::vector<LintFinding> findings;
    LintStats   stats;
};

using LintTextReader = std::function<std::optional<std::string>(const std::string& path)>;

// The rules' hash as stored in lint_files.
std::string lintRulesHash(const LintRuleSet& rules);

// The files of unit `unitPath` (itself and what it includes) that a rule of
// `rules` applies to, with what the lint reads of each. Unless `force`, a
// file linted before with the same text and rules is left out.
std::vector<LintWork> prepareLint(const SymbolDatabase& db, const LintRuleSet& rules,
                                  const std::string& unitPath, const LintTextReader& read,
                                  bool force);

// Evaluates `work`'s findings.
void evaluateLint(const LintRuleSet& rules, LintWork& work);

// Replaces `work`'s file's 'lint' diagnostics (subject = the rule id) and
// records what it was linted with.
void storeLint(SymbolDatabase& db, const LintRuleSet& rules, const LintWork& work);

// All three for every unit of `units`, reading files from disk: what
// `--build-db` and `--lint` do. Returns the number of findings.
size_t lintUnits(SymbolDatabase& db, const LintRuleSet& rules,
                 const std::vector<std::string>& units);
