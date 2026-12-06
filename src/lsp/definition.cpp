#include "lsp/definition.h"
#include "lsp/macro_resolution.h"
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"

lsp::TextDocument_DefinitionResult DefinitionProvider::getDefinition(
    const lsp::DefinitionParams& params, SymbolDatabase& db, const std::string& docText)
{
    const std::string curPath{params.textDocument.uri.path()};
    // A macro name lands on its `define, never on a same-named symbol.
    if (auto at = macroNameAt(docText, params.position.line, params.position.character)) {
        const auto macro =
            pickMacro(db, at->name, curPath, static_cast<int>(at->line) + 1);
        if (!macro) return nullptr;
        lsp::Location loc;
        loc.uri   = clientUri(macro->filePath);
        loc.range = makeRange(macro->line, macro->col, static_cast<int>(macro->name.size()));
        return lsp::Definition{loc};
    }

    const auto resolved = resolveSymbolAt(db, curPath, docText,
                                          params.position.line, params.position.character);
    if (!resolved) return nullptr;
    const SymbolRow& best = resolved->row;

    lsp::Location loc;
    loc.uri   = clientUri(best.filePath);
    loc.range = makeRange(best.line, best.col, static_cast<int>(best.name.size()));
    return lsp::Definition{loc};
}

namespace {
lsp::Location locationOf(const SymbolRow& r)
{
    lsp::Location loc;
    loc.uri   = clientUri(r.filePath);
    loc.range = makeRange(r.line, r.col, static_cast<int>(r.name.size()));
    return loc;
}
} // namespace

lsp::TextDocument_TypeDefinitionResult DefinitionProvider::getTypeDefinition(
    const lsp::TypeDefinitionParams& params, SymbolDatabase& db, const std::string& docText)
{
    const std::string curPath{params.textDocument.uri.path()};
    if (macroNameAt(docText, params.position.line, params.position.character)) return nullptr;
    const auto resolved = resolveSymbolAt(db, curPath, docText, params.position.line,
                                          params.position.character);
    if (!resolved) return nullptr;
    const auto type = typeDefinitionOf(db, *resolved);
    if (!type) return nullptr;
    return lsp::Definition{locationOf(*type)};
}

lsp::TextDocument_DeclarationResult DefinitionProvider::getDeclaration(
    const lsp::DeclarationParams& params, SymbolDatabase& db, const std::string& docText)
{
    lsp::DefinitionParams dp;
    dp.textDocument = params.textDocument;
    dp.position     = params.position;
    const std::string curPath{params.textDocument.uri.path()};
    if (!macroNameAt(docText, params.position.line, params.position.character)) {
        const auto resolved = resolveSymbolAt(db, curPath, docText, params.position.line,
                                              params.position.character);
        if (resolved && (resolved->row.kind == "Function" || resolved->row.kind == "Task") &&
            resolved->row.endLine > 0)
            for (const auto& r : db.findSymbolsInScope(resolved->row.scope, resolved->row.name))
                if (r.kind == resolved->row.kind && r.endLine == 0)
                    return lsp::Declaration{locationOf(r)};
    }
    auto def = getDefinition(dp, db, docText);
    if (def.isNull()) return nullptr;
    return lsp::Declaration{std::get<lsp::Location>(def.get<lsp::Definition>())};
}
