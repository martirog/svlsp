#pragma once
// Project-defined lint rules (plan.md §6.50): `.svlsp-lint.json` beside the
// project config, or the file a config's "lintRules" names. Loaded once per
// change of the file; each rule's regexes compiled once.

#include <cstdint>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <vector>

struct LintPattern {
    std::string text;   // as written
    std::regex  regex;  // ECMAScript
    std::string literal; // a substring every match contains ("" when unknown):
                         // a cheap find() before the regex (plan.md §6.50 S2)
};

struct LintRule {
    enum class Match { Declaration, Text, Call, Type };
    enum class Where { Code, Comments, Any }; // Text: what of a line is searched

    std::string id;
    Match       match{Match::Declaration};
    int         severity{2};           // LSP: 1 error, 2 warning, 3 info, 4 hint
    std::string message;
    std::vector<std::string> files;    // globs relative to the rules' base dir
    std::vector<std::string> excludeFiles;
    std::vector<std::string> within;   // enclosing scope kinds; empty = anywhere
    int         line{0};               // the rule's line in the rules file

    // Declaration: all given must match.
    std::vector<std::string> kinds;    // ParseRecord kind names; empty = any
    std::optional<LintPattern> name;   // Declaration/Call/Type: the name
    std::optional<LintPattern> type;   // Declaration: the row's detail
    std::optional<LintPattern> scope;  // Declaration: the row's scope
    std::optional<LintPattern> qualifier; // Call/Type: `C::`/`pkg::`
    // Text.
    std::optional<LintPattern> pattern;
    Where       where{Where::Code};
};

// An override of any diagnostic's severity (plan.md §6.50 S4).
struct LintOverride {
    std::string source;                // "" = any; else a source name
    std::string rule;                  // "" = any; else a lint rule id
    std::optional<LintPattern> message;
    std::vector<std::string> files;
    std::vector<std::string> excludeFiles;
    int         severity{0};           // 0 = off (dropped), else LSP severity
};

struct LintRuleSet {
    std::string path;                  // the rules file
    std::string baseDir;               // globs are relative to this
    std::vector<LintRule> rules;
    std::vector<LintOverride> overrides;
    // What didn't load: (1-based line in the rules file, message).
    std::vector<std::pair<int, std::string>> problems;
    uint64_t    hash{0};               // of the file's text: what was linted with it

    bool empty() const { return rules.empty() && overrides.empty(); }
};

// Parses a rules file's text. A rule that doesn't load is left out, with a
// problem naming it; a file that isn't JSON gives no rules and one problem.
LintRuleSet parseLintRules(const std::string& text, const std::string& path,
                           const std::string& baseDir);

// Reads and parses `path`; nullopt when there is no such file.
std::optional<LintRuleSet> loadLintRules(const std::string& path, const std::string& baseDir);

// The rules file a project config uses: its "lintRules" (relative to the
// config's directory), else `.svlsp-lint.json` beside it; "" for none.
std::string lintRulesPathFor(const std::string& configPath, const std::string& lintRulesKey);

// Whether `path` (absolute) is one a rule with these globs lints: under
// `baseDir` and matching `files` (when given), and not `excludeFiles`.
// Globs: `*` (not `/`), `**` (any depth), `?`; relative to `baseDir`.
bool lintAppliesTo(const std::string& path, const std::string& baseDir,
                   const std::vector<std::string>& files,
                   const std::vector<std::string>& excludeFiles);

// The glob matcher itself, on a relative path.
bool globMatch(const std::string& glob, const std::string& path);

// "error" -> 1, "warning" -> 2, "info" -> 3, "hint" -> 4, "off" -> 0;
// nullopt when unknown.
std::optional<int> severityFromName(const std::string& name);

// The source names an override names (plan.md §6.50 S4), from a stored
// row's source: 'compile' is "syntax"; the rest are themselves.
std::string publicSourceName(const std::string& storedSource);
