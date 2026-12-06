#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"

// DefinitionProvider handles textDocument/definition requests.
class DefinitionProvider {
public:
    static lsp::TextDocument_DefinitionResult getDefinition(
        const lsp::DefinitionParams& params, SymbolDatabase& db, const std::string& docText);

    // textDocument/typeDefinition (plan.md §6.59 S1): typeDefinitionOf the
    // symbol at the position.
    static lsp::TextDocument_TypeDefinitionResult getTypeDefinition(
        const lsp::TypeDefinitionParams& params, SymbolDatabase& db, const std::string& docText);

    // textDocument/declaration (plan.md §6.59 S2): an out-of-class method
    // body goes to its extern prototype; anything else as definition.
    static lsp::TextDocument_DeclarationResult getDeclaration(
        const lsp::DeclarationParams& params, SymbolDatabase& db, const std::string& docText);
};
