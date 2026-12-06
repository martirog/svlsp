#pragma once

#include <lsp/messages.h>
#include <functional>
#include <optional>
#include <string>
#include "db/symbol_database.h"

// Type hierarchy (plan.md §6.53): a class's base and interface classes
// (supertypes) and the classes extending or implementing it (subtypes).
//   - The standard 3.17 requests: textDocument/prepareTypeHierarchy, then
//     typeHierarchy/supertypes and typeHierarchy/subtypes on its item.
//     `data` holds the class row's {path, line, col}.
//   - lsp-treemacs's pre-3.17 textDocument/typeHierarchy ({textDocument,
//     position, direction: 0 sub / 1 super / 2 both, resolve: levels}): one
//     item with `children` and/or `parents` filled `resolve` levels deep
//     (at most 5, D1). lsp-treemacs asks again at a child's range start, so
//     an item's range is its name.
// Only a name that resolves to a Class row has a hierarchy (D2: a variable
// of a class type has none).
class TypeHierarchyProvider {
public:
    static lsp::TextDocument_PrepareTypeHierarchyResult prepare(
        const lsp::TypeHierarchyPrepareParams& params, SymbolDatabase& db,
        const std::string& docText);
    static lsp::TypeHierarchy_SupertypesResult supertypes(
        const lsp::TypeHierarchySupertypesParams& params, SymbolDatabase& db);
    static lsp::TypeHierarchy_SubtypesResult subtypes(
        const lsp::TypeHierarchySubtypesParams& params, SymbolDatabase& db);

    // The pre-3.17 request. `path` is the (internal) path of
    // params.textDocument.uri, `text` that file's current text.
    static lsp::json::Value legacy(const lsp::json::Value& params, const std::string& path,
                                   const std::string& text, SymbolDatabase& db);
};
