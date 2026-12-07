#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"

// textDocument/semanticTokens/range (plan.md §6.63, S1): the file's own
// declarations coloured by what they declare -- packages, classes, types,
// enums and their values, parameters, signals and class properties,
// functions and methods, design units -- plus every `macro use and
// `define name. No modifiers. From the file's rows,
// with no resolution: S0 measured resolving every name of a screen at
// 60 ms on gen (over its 50 ms rule), so uses aren't coloured (S2, S3 not
// done).
class SemanticTokensProvider {
public:
    // The legend, in the order the token type indices use.
    static const std::vector<std::string>& tokenTypes();
    static const std::vector<std::string>& tokenModifiers();

    // [startLine, endLine) 0-based, whole lines.
    static lsp::SemanticTokens getTokens(const std::string& path, const std::string& text,
                                         SymbolDatabase& db, unsigned startLine, unsigned endLine);
};
