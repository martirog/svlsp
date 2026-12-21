#include "lint/lint_runner.h"

#include <svfront/file_utils.h>
#include "db/compilation_controller.h"
#include "db/symbol_database.h"

#include <algorithm>
#include <map>

std::string lintRulesHash(const LintRuleSet& rules)
{
    return std::to_string(rules.hash);
}

std::vector<LintWork> prepareLint(const SymbolDatabase& db, const LintRuleSet& rules,
                                  const std::string& unitPath, const LintTextReader& read,
                                  bool force)
{
    std::vector<LintWork> out;
    std::vector<std::string> files{unitPath};
    for (auto& f : db.includedFilesOf(unitPath))
        if (f != unitPath) files.push_back(std::move(f));
    const std::string rulesHash = lintRulesHash(rules);
    const bool wantRefs = std::any_of(rules.rules.begin(), rules.rules.end(), [](const auto& r) {
        return r.match == LintRule::Match::Call || r.match == LintRule::Match::Type;
    });
    const bool wantText = std::any_of(rules.rules.begin(), rules.rules.end(),
                                      [](const auto& r) { return r.match == LintRule::Match::Text; });

    // The unit's calls and type references, by file.
    std::map<std::string, std::vector<LintRef>> calls, types;
    const int64_t unitId = db.fileIdFor(unitPath);
    if (wantRefs && unitId >= 0) {
        for (const auto& c : CompilationController::storedCalls(db.unitChecks(unitId, "calls")))
            calls[c.file.empty() ? unitPath : c.file].push_back(
                {c.calleeName, c.calleeScope, c.nameLine ? c.nameLine : c.line,
                 c.nameLine ? c.nameColumn : c.column});
        for (const auto& t : CompilationController::storedTypeRefs(db.unitChecks(unitId, "types")))
            types[t.file.empty() ? unitPath : t.file].push_back(
                {t.name, t.qualifier, t.line, t.column});
    }

    for (const auto& path : files) {
        if (!lintWanted(rules, path)) continue;
        const int64_t fid = db.fileIdFor(path);
        if (fid < 0) continue;
        LintWork w;
        w.path = path;
        w.fileId = fid;
        if (auto text = read(path)) w.text = std::move(*text);
        w.textHash = CompilationController::textHash(w.text);
        // The rows come from another text (an edit not compiled yet): its
        // compile lints it again.
        if (const std::string stored = db.getFileHash(path); !stored.empty() && stored != w.textHash)
            continue;
        if (!force) {
            const auto state = db.lintState(fid);
            if (state && state->first == w.textHash && state->second == rulesHash) continue;
        }
        if (!wantText) w.text.clear();
        w.input.path = path;
        for (const auto& r : db.symbolsForFile(path))
            w.input.rows.push_back({r.name, r.kind, r.scope, r.detail, r.line, r.col, r.endLine});
        if (auto it = calls.find(path); it != calls.end()) w.input.calls = std::move(it->second);
        if (auto it = types.find(path); it != types.end()) w.input.types = std::move(it->second);
        out.push_back(std::move(w));
    }
    return out;
}

void evaluateLint(const LintRuleSet& rules, LintWork& work)
{
    work.input.text = work.text.empty() ? nullptr : &work.text;
    work.findings = lintFile(rules, work.input, &work.stats);
}

void storeLint(SymbolDatabase& db, const LintRuleSet& rules, const LintWork& work)
{
    std::vector<svfront::ParseError> diags;
    std::vector<std::string> subjects;
    for (const auto& f : work.findings) {
        diags.push_back(f.diag);
        subjects.push_back(f.ruleId);
    }
    db.replaceDiagnostics(work.fileId, diags, subjects, "lint");
    db.setLintState(work.fileId, work.textHash, lintRulesHash(rules));
}

size_t lintUnits(SymbolDatabase& db, const LintRuleSet& rules,
                 const std::vector<std::string>& units)
{
    size_t findings = 0;
    const LintTextReader read = [](const std::string& p) { return svfront::readFile(p); };
    for (const auto& unit : units)
        for (auto& w : prepareLint(db, rules, unit, read, /*force=*/false)) {
            evaluateLint(rules, w);
            findings += w.findings.size();
            storeLint(db, rules, w);
        }
    return findings;
}
