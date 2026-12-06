#pragma once

#include <lsp/messages.h>
#include <vector>
#include "db/symbol_database.h"

// ImplementationProvider handles textDocument/implementation (plan.md §6.52).
//   - On a class (its name, or any name resolving to a Class row): every
//     class that extends or implements it, transitively (allSubclasses).
//   - On a method (its name, its prototype, or a call): the bodies that
//     can run -- the method's class's own body (an extern method's
//     out-of-class body) and every override's body in a subclass,
//     transitively. A pure virtual method (an interface class's too) has
//     only the overrides. `new` has only its own class's body.
//   - On a function or task outside a class: its body.
// Anything else (and an unresolved name) gets null.
class ImplementationProvider {
public:
    static lsp::TextDocument_ImplementationResult getImplementation(
        const lsp::ImplementationParams& params, SymbolDatabase& db, const std::string& docText);

    // The rows getImplementation answers with (unit tests, code lens).
    static std::vector<SymbolRow> implementationsOf(SymbolDatabase& db, const SymbolRow& row);
};
