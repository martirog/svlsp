#include "lsp/lint_report.h"

#include <svfront/file_utils.h>
#include <svfront/path_names.h>
#include "db/database.h"
#include "lint/lint_filter.h"
#include "lint/lint_rules.h"
#include "lsp/project_registry.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <tuple>

LintReport lintReport(const std::string& configPath, const std::string& dbPath)
{
    namespace fs = std::filesystem;
    LintReport report;
    try {
        const std::string canon = svfront::pathnames::canonical(configPath);
        const std::string baseDir = fs::path(canon).parent_path().string();
        const ProjectConfig config = ProjectRegistry::parseConfig(canon);
        std::optional<LintRuleSet> rules;
        if (const std::string p = lintRulesPathFor(canon, config.lintRules); !p.empty())
            rules = loadLintRules(p, baseDir);

        Database db(dbPath);
        auto stmt = db.prepare(
            "SELECT f.path, d.line, d.col, d.severity, d.message, d.source, d.subject, d.end_col "
            "FROM diagnostics d JOIN files f ON f.id = d.file_id");
        std::map<std::string, std::vector<FilterRow>> byFile;
        while (stmt.step()) {
            std::string path = stmt.columnText(0);
            std::string source = stmt.columnText(5);
            if (source != "lint" && !lintAppliesTo(path, baseDir, {}, {})) continue;
            byFile[path].push_back({{static_cast<int>(stmt.columnInt(1)),
                                     static_cast<int>(stmt.columnInt(2)), stmt.columnText(4), {},
                                     static_cast<int>(stmt.columnInt(3)),
                                     static_cast<int>(stmt.columnInt(7))},
                                    std::move(source), stmt.columnText(6)});
        }
        static const char* names[] = {"", "error", "warning", "info", "hint"};
        std::vector<std::tuple<std::string, int, int, std::string>> out;
        for (auto& [path, rows] : byFile) {
            // The id is printed after the message: keep it beside each row.
            std::vector<std::string> ids;
            for (auto& r : rows) {
                ids.push_back(diagnosticId(r.source, r.subject));
                r.diag.file = ids.back(); // carried through the filter
            }
            const auto text = svfront::readFile(path);
            for (const auto& d : filterDiagnostics(rules ? &*rules : nullptr, path,
                                                   text ? &*text : nullptr, std::move(rows))) {
                const int sev = std::clamp(d.severity, 1, 4);
                ++report.counts[sev];
                out.emplace_back(path, d.line, d.column,
                                 path + ":" + std::to_string(d.line) + ":" +
                                     std::to_string(d.column + 1) + ": " + names[sev] + ": " +
                                     d.message + " [" + d.file + "]");
            }
        }
        std::sort(out.begin(), out.end());
        for (auto& o : out) report.lines.push_back(std::move(std::get<3>(o)));
    } catch (const std::exception& e) {
        report.error = e.what();
    }
    return report;
}

bool lintFails(const LintReport& report, const std::string& failOn)
{
    const auto level = severityFromName(failOn);
    if (failOn == "none" || !level || *level == 0) return false;
    for (int s = 1; s <= *level; ++s)
        if (report.counts[s]) return true;
    return false;
}
