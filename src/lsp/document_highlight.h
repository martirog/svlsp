#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"

// DocumentHighlightProvider handles textDocument/documentHighlight (plan.md
// §6.51): the cursor symbol's occurrences in the requesting file only, from
// ReferencesProvider::findOccurrences restricted to that file. A declaration
// is a `Write` highlight, every other use `Text` (D1). A cursor that doesn't
// resolve (a keyword, a number, an unknown name) gets null (D2).
class DocumentHighlightProvider {
public:
    static lsp::TextDocument_DocumentHighlightResult getHighlights(
        const lsp::DocumentHighlightParams& params, SymbolDatabase& db,
        const std::string& docText);
};
