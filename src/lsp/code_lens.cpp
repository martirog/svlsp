#include "code_lens.h"
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"
#include <map>
#include <set>

namespace {

std::string qualifiedScope(const SymbolRow& r)
{
    return r.scope.empty() ? r.name : r.scope + "::" + r.name;
}

lsp::json::Value locationJson(const SymbolRow& r)
{
    const auto range = makeRange(r.line, r.col, static_cast<int>(r.name.size()));
    lsp::json::Object loc;
    loc["uri"] = clientUri(r.filePath).toString();
    lsp::json::Object start, end, rng;
    start["line"] = static_cast<int>(range.start.line);
    start["character"] = static_cast<int>(range.start.character);
    end["line"] = static_cast<int>(range.end.line);
    end["character"] = static_cast<int>(range.end.character);
    rng["start"] = std::move(start);
    rng["end"] = std::move(end);
    loc["range"] = std::move(rng);
    return loc;
}

lsp::CodeLens lens(const SymbolRow& at, const std::string& title, const std::vector<SymbolRow>& targets)
{
    lsp::CodeLens l;
    l.range = makeRange(at.line, at.col, static_cast<int>(at.name.size()));
    lsp::json::Object pos;
    pos["line"] = static_cast<int>(l.range.start.line);
    pos["character"] = static_cast<int>(l.range.start.character);
    lsp::json::Array locs;
    for (const auto& t : targets) locs.push_back(locationJson(t));
    l.command = lsp::Command{
        .title     = title,
        .command   = CodeLensProvider::kShowImplementations,
        .arguments = lsp::LSPArray{clientUri(at.filePath).toString(), std::move(pos), std::move(locs)},
    };
    return l;
}

} // namespace

lsp::TextDocument_CodeLensResult CodeLensProvider::getLenses(const std::string& path,
                                                             SymbolDatabase& db)
{
    const auto rows = db.symbolsForFile(path);
    // The file's methods, by their class's scope.
    std::map<std::string, std::vector<const SymbolRow*>> methods;
    for (const auto& r : rows)
        if ((r.kind == "Function" || r.kind == "Task") && r.name != "new") methods[r.scope].push_back(&r);

    lsp::Array<lsp::CodeLens> out;
    for (const auto& cls : rows) {
        if (cls.kind != "Class") continue;
        const auto subs = allSubclasses(db, cls);
        if (subs.empty()) continue;
        out.push_back(lens(cls, std::to_string(subs.size()) +
                                    (subs.size() == 1 ? " subclass" : " subclasses"),
                           subs));
        // Overrides: a subclass declaring a method of the same name (one
        // name query per method).
        std::set<std::string> subScopes;
        for (const auto& s : subs) subScopes.insert(qualifiedScope(s));
        // A prototype and its out-of-class body: one lens, on the first.
        std::set<std::string> done;
        for (const SymbolRow* m : methods[qualifiedScope(cls)]) {
            if (!done.insert(m->name).second) continue;
            std::vector<SymbolRow> overrides;
            std::set<std::string> classes;
            // Bodies only, as go-to-implementation lists them (plan.md §6.76
            // D3): a subclass's `pure virtual` or extern prototype alone is
            // no override to open.
            for (auto& r : db.findSymbolsByName(m->name))
                if ((r.kind == "Function" || r.kind == "Task") && r.endLine > 0 &&
                    subScopes.count(r.scope) && classes.insert(r.scope).second)
                    overrides.push_back(r);
            if (overrides.empty()) continue;
            out.push_back(lens(*m, "overridden in " + std::to_string(overrides.size()), overrides));
        }
    }
    return out;
}
