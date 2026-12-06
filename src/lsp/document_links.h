#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"

// textDocument/documentLink (plan.md §6.60): the file name of each
// `` `include "file.svh" `` (or `<file.svh>`) the last compile resolved is a
// link to that file. Only resolved includes (include_sites) have one; an
// unresolved include is already a diagnostic (plan.md §6.35).
class DocumentLinksProvider {
public:
    static lsp::TextDocument_DocumentLinkResult getLinks(const lsp::DocumentLinkParams& params,
                                                         SymbolDatabase& db,
                                                         const std::string& docText);
};
