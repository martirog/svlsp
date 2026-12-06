#pragma once
// `svlsp --lint <config>` (plan.md §6.50 S5): the diagnostics of a project's
// files, as an editor would show them (overrides and suppression comments
// applied), one line each, for CI.

#include <string>
#include <vector>

struct LintReport {
    // "file:line:col: severity: message [id]", sorted by file, line, column
    // (line and column 1-based).
    std::vector<std::string> lines;
    size_t counts[5]{};  // by LSP severity (1 error ... 4 hint)
    std::string error;   // set when the report couldn't be made
};

// The report of the project `configPath` from the database `dbPath` a
// --build-db of it wrote: every diagnostic of the files under the config's
// directory, and every lint finding wherever its rule put it.
LintReport lintReport(const std::string& configPath, const std::string& dbPath);

// Whether `report` fails at `failOn` ("error", "warning", "info", "hint"
// or "none"): a diagnostic at that severity or worse.
bool lintFails(const LintReport& report, const std::string& failOn);
