#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"

// textDocument/inlayHint (plan.md §6.56): each positional argument in the
// requested range labelled with its formal -- `f(a: 1, b: x)`, a macro's
// parameters (`` `uvm_info(ID: "drv", ...) ``), an instance's positional
// ports and `#(...)` parameters. What a `(` takes comes from
// SignatureHelpProvider::formalsAtParen / formalsOfCall: the exact callee,
// or the one signature help shows (a bare call's name-only guess, a
// built-in method; plan.md §6.76 D2). Named
// arguments (`.a(x)`), empty slots (D2) and an argument that is just the
// formal's own name (D1) get none.
class InlayHintsProvider {
public:
    static lsp::TextDocument_InlayHintResult getHints(const lsp::InlayHintParams& params,
                                                      SymbolDatabase& db,
                                                      const std::string& docText);
};
