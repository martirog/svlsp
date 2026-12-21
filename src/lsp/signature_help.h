#pragma once

#include <lsp/messages.h>
#include "db/symbol_database.h"
#include "lsp/symbol_resolution.h"

// SignatureHelpProvider handles textDocument/signatureHelp requests.
//
// A macro invocation (`` `uvm_info( ``, plan.md §6.29 part A) is checked
// first: the macro's parameters come from SymbolDatabase::findMacros (the
// macros table, filled from the preprocessor's `define records). It never
// falls through -- an unknown or object-like macro gets null, never a
// same-named function or keyword.
//
// Next, a keyword construct's header (`for (`, `foreach (`, `case (`,
// assertion forms, `randomize(`; plan.md §6.29 part B), from the static
// table in lsp/sv_keyword_signatures.h -- a keyword is never a
// user-declared name. Otherwise, these call-header shapes, tried in order
// (plan.md §6.22 + its own follow-up section, plus §6.27 for the third):
//   1. Module/interface/program instantiation port lists
//      (`MyModule u_inst ( ... )`) -- ParseRecordKind::Port rows recorded by
//      enterAnsi_port_declaration (name + direction only).
//   2. Bare (undotted) function/task calls (`my_func( ... )`, including a
//      class method called bare from inside its own class, and a
//      `Class::`/`pkg::`-qualified call) -- ParseRecordKind::Port rows
//      recorded by enterTf_port_item (sv_tree_walker.cpp), reusing the
//      same kind since a function/task parameter is semantically the same
//      shape (name + direction + type, plus an optional default value
//      rendered after the name -- see portLabel() in symbol_utils.h and
//      PARAM_DEFAULT_VALUE_SEP in parse_record.h).
//   3. Dotted calls (`obj.method(`, or a longer chain `obj.field.method(`).
//   Shapes 2 and 3 resolve the call name with resolveSymbolAt
//   (lsp/symbol_resolution.h), the resolver hover and definition use, and
//   keep only an exact Function/Task. A qualified or dotted call fails
//   closed (null) otherwise (plan.md §6.26); an unqualified one nothing
//   visible declares falls back to a name-only Function/Task search.
//   4. System tasks/functions (`$display(`, `$clog2(`, plan.md §6.29 part
//      C) -- an unqualified `$name(` bare call that finds no Function/Task
//      row falls back to the static table in lsp/sv_system_tasks.h. A name
//      not in the table (a vendor/PLI task) stays null.
class SignatureHelpProvider {
public:
    // What the `(` at `parenOffset` of `text` (comments and strings
    // blanked) takes arguments of, for inlay hints (plan.md §6.56): the
    // formal names, in order. A macro's parameters (`macro` set); a
    // function, task or constructor resolved exactly (no name-only
    // fallback); an instance's ports (`Type inst (` or `Type #(...) inst (`)
    // or parameters (`Type #(`). nullopt for anything else -- a keyword
    // header, a system task, an unresolved name. With `resolveCalls`
    // false, a function or task call comes back unresolved: `names` empty,
    // `callName` the name's position, for the caller to resolve many at
    // once (resolveSymbolsAt) and pass to formalsOfCallee.
    // `callName`'s call is a bare name (not `a.f(`, not `P::f(`) when
    // `bareCall` is set: only that shape takes signature help's name-only
    // guess (plan.md §6.76 D2).
    struct Formals {
        std::vector<std::string> names;
        bool macro{false};
        std::optional<lsp::Position> callName{};
        bool bareCall{false};
    };
    static std::optional<Formals> formalsAtParen(SymbolDatabase& db, const std::string& path,
                                                 const std::string& text, size_t parenOffset,
                                                 bool resolveCalls = true);
    // A resolved callee's formal names: an exact function, task, sequence,
    // property or let; nullopt otherwise.
    static std::optional<std::vector<std::string>> formalsOfCallee(
        SymbolDatabase& db, const std::optional<ResolvedSymbol>& callee);
    // The formals of the call at `f.callName`, as signature help finds
    // them (plan.md §6.76 D2): the exactly resolved callee; else, for a
    // bare call, the best same-named function or task anywhere (the guess
    // signature help shows, for a file whose imports aren't known); else,
    // for `x.m(`, a built-in type's method. nullopt when none.
    static std::optional<std::vector<std::string>> formalsOfCall(
        SymbolDatabase& db, const std::string& path, const std::string& text, const Formals& f,
        const std::optional<ResolvedSymbol>& callee);
    // The callable a bare, unresolved call `name(` most likely means: the
    // best same-named function, task, sequence, property or let
    // (pickBestSymbol). Signature help's and inlay hints' one guess.
    static std::optional<SymbolRow> guessCallee(SymbolDatabase& db, const std::string& path,
                                                const std::string& name);

    static lsp::TextDocument_SignatureHelpResult getSignatureHelp(
        const lsp::SignatureHelpParams& params, SymbolDatabase& db,
        const std::string& docText);
};
