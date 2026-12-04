#include "lsp/document_symbols.h"
#include "lsp/symbol_utils.h"
#include <unordered_map>

lsp::TextDocument_DocumentSymbolResult DocumentSymbolsProvider::getDocumentSymbols(
    const lsp::DocumentSymbolParams& params, SymbolDatabase& db)
{
    const std::string path{params.textDocument.uri.path()};
    const auto rows = db.symbolsForFile(path);
    if (rows.empty()) return nullptr;

    // A Function/Task's detail is `int (int a, int b)` (plan.md §6.46 S4):
    // its ports from this file's own rows, grouped by scope; a callable with
    // none here (no arguments, or an out-of-block body whose ports another
    // file holds) asks the DB for all of those in one call.
    auto qualified = [](const SymbolRow& r) {
        return r.scope.empty() ? r.name : r.scope + "::" + r.name;
    };
    auto isCallable = [](const SymbolRow& r) { return r.kind == "Function" || r.kind == "Task"; };
    std::unordered_map<std::string, std::vector<SymbolRow>> ports;
    {
        std::unordered_map<std::string, std::vector<SymbolRow>> local;
        for (const auto& r : rows)
            if (r.kind == "Port") local[r.scope].push_back(r);
        std::vector<std::string> missing;
        for (const auto& r : rows) {
            if (!isCallable(r)) continue;
            const std::string q = qualified(r);
            if (ports.count(q)) continue;
            if (auto it = local.find(q); it != local.end()) ports[q] = SymbolDatabase::firstPortSet(it->second);
            else missing.push_back(q);
        }
        if (!missing.empty())
            for (auto& [scope, ps] : db.portsOfScopes(missing)) ports[scope] = std::move(ps);
    }

    lsp::Array<lsp::DocumentSymbol> result;
    result.reserve(rows.size());
    for (const auto& row : rows) {
        if (row.kind == "Block") continue; // a scope, not a declaration
        if (isForwardTypedef(row)) continue; // the real declaration is listed
        lsp::Range selRange = makeRange(row.line, row.col,
                                        static_cast<int>(row.name.size()));
        // Scope-defining symbols span from their start line to their end line.
        lsp::Range symRange = (row.endLine > 0)
            ? lsp::Range{{static_cast<unsigned>(row.line - 1), 0},
                         {static_cast<unsigned>(row.endLine - 1), 0}}
            : selRange;

        lsp::DocumentSymbol sym;
        sym.name           = row.name;
        sym.kind           = symbolKindFor(row.kind);
        sym.range          = symRange;
        sym.selectionRange = selRange;
        if (isCallable(row)) {
            const auto it = ports.find(qualified(row));
            const CallableSignature sig = callableSignature(
                row, it == ports.end() ? std::vector<SymbolRow>{} : it->second);
            sym.detail = (sig.ret.empty() ? "" : sig.ret + " ") + paramList(sig);
        } else if (std::string detail = displayDetail(row); !detail.empty())
            sym.detail = std::move(detail);
        result.push_back(std::move(sym));
    }
    return result;
}
