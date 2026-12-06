#include "implementation.h"
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"
#include <set>
#include <tuple>

namespace {

bool isCallableRow(const SymbolRow& r) { return r.kind == "Function" || r.kind == "Task"; }

std::string qualifiedScope(const SymbolRow& r)
{
    return r.scope.empty() ? r.name : r.scope + "::" + r.name;
}

// The Class row whose own scope is `scope`, if any.
std::optional<SymbolRow> classOfScope(SymbolDatabase& db, const std::string& scope)
{
    if (scope.empty()) return std::nullopt;
    const auto sep = scope.rfind("::");
    const std::string name = sep == std::string::npos ? scope : scope.substr(sep + 2);
    for (auto& r : db.findSymbolsByName(name))
        if (r.kind == "Class" && qualifiedScope(r) == scope) return r;
    return std::nullopt;
}

// The Function/Task bodies (rows with a span) named `name` in `scope`.
void appendBodies(SymbolDatabase& db, const std::string& scope, const std::string& name,
                  std::vector<SymbolRow>& out)
{
    for (auto& r : db.findSymbolsInScope(scope, name))
        if (isCallableRow(r) && r.endLine > 0) out.push_back(r);
}

} // namespace

std::vector<SymbolRow> ImplementationProvider::implementationsOf(SymbolDatabase& db,
                                                                 const SymbolRow& row)
{
    std::vector<SymbolRow> out;
    if (row.kind == "Class") return allSubclasses(db, row);
    if (!isCallableRow(row)) return out;

    const auto cls = classOfScope(db, row.scope);
    if (!cls) {
        appendBodies(db, row.scope, row.name, out);
        return out;
    }
    appendBodies(db, qualifiedScope(*cls), row.name, out);
    if (row.name != "new")
        for (const auto& sub : allSubclasses(db, *cls))
            appendBodies(db, qualifiedScope(sub), row.name, out);

    std::set<std::tuple<std::string, int, int>> seen;
    std::erase_if(out, [&](const SymbolRow& r) {
        return !seen.insert({r.filePath, r.line, r.col}).second;
    });
    return out;
}

lsp::TextDocument_ImplementationResult ImplementationProvider::getImplementation(
    const lsp::ImplementationParams& params, SymbolDatabase& db, const std::string& docText)
{
    const auto target = resolveSymbolAt(db, std::string{params.textDocument.uri.path()}, docText,
                                        params.position.line, params.position.character);
    if (!target) return nullptr;
    const auto rows = implementationsOf(db, target->row);
    if (rows.empty()) return nullptr;
    lsp::Array<lsp::Location> locations;
    for (const auto& r : rows)
        locations.push_back(lsp::Location{
            .uri   = clientUri(r.filePath),
            .range = makeRange(r.line, r.col, static_cast<int>(r.name.size())),
        });
    return lsp::Definition{std::move(locations)};
}
