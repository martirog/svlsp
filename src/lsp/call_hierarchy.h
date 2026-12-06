#pragma once

#include <lsp/messages.h>
#include <functional>
#include <optional>
#include <string>
#include "db/symbol_database.h"

// Call hierarchy (plan.md §6.54): textDocument/prepareCallHierarchy, then
// callHierarchy/incomingCalls and callHierarchy/outgoingCalls on its item.
//   - prepare: the Function/Task at the position (its declaration,
//     prototype, body or a call). `data` holds its row's {path, line, col}.
//   - incoming: ReferencesProvider::findOccurrences of the item (attached
//     library files included when it is declared in one), keeping the hits
//     that are calls -- the name followed by `(`, or a whole statement (a
//     task called without parentheses) -- grouped by the innermost
//     Function/Task around them, else the module, program, interface,
//     package or class (D2). A call through a base handle counts (D1: as
//     references, the override family).
//   - outgoing: in the item's body, each identifier that is a call
//     (as above), resolved in one batch; the Function/Task rows it lands on,
//     grouped by callee. `new(` resolves to the class's `new` (D3).
class CallHierarchyProvider {
public:
    using TextFor = std::function<std::optional<std::string>(const std::string&)>;

    static lsp::TextDocument_PrepareCallHierarchyResult prepare(
        const lsp::CallHierarchyPrepareParams& params, SymbolDatabase& db,
        const std::string& docText);
    static lsp::CallHierarchy_IncomingCallsResult incoming(
        const lsp::CallHierarchyIncomingCallsParams& params, SymbolDatabase& db,
        const TextFor& textFor);
    static lsp::CallHierarchy_OutgoingCallsResult outgoing(
        const lsp::CallHierarchyOutgoingCallsParams& params, SymbolDatabase& db,
        const TextFor& textFor);
};
