#pragma once

#include <lsp/messages.h>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include "db/symbol_database.h"

// ReferencesProvider handles textDocument/references requests.
//
// There is no reference-tracking table in this schema, only declarations
// (see plan.md §6.21's own research note on the same underlying gap), so the
// candidates are a lexical whole-word search across every file the DB knows
// about, the attached library DBs' included when the symbol is declared in
// one (symbol_utils.h's findIdentifierOccurrences; comments and string
// literals excluded). Each candidate is then resolved with resolveSymbolsAt
// (plan.md §6.30 step B) and kept only if it refers to the same
// declaration as the cursor:
//   - an exact resolution must land on the cursor's own row, or for a
//     class method on the same override family (overrideFamilyRoot: an
//     override, or the base method it overrides), so a same-named signal in
//     another module, a local shadowing a field, or an unrelated class's
//     same-named member is dropped;
//   - a name-only fallback resolution (exact=false: a struct or
//     hierarchical receiver, an unknown package, ...) is kept, as before
//     step B, rather than silently dropping a real use it can't type;
//   - an understood qualifier/receiver with no such member (nullopt) is
//     dropped.
// If the cursor itself only resolves by fallback, every resolvable hit is
// kept (the pre-step-B lexical behavior).
class ReferencesProvider {
public:
    // `textForPath(path)` returns the current text for `path` (an open
    // buffer's live text, or disk content for a closed file), or
    // std::nullopt if unavailable (e.g. deleted since last compiled).
    // `docText` is the requesting file's own current text, used to resolve
    // the identifier under the cursor.
    static lsp::TextDocument_ReferencesResult getReferences(
        const lsp::ReferenceParams& params, SymbolDatabase& db,
        const std::string& docText,
        const std::function<std::optional<std::string>(const std::string&)>& textForPath);

    // One kept occurrence: 0-based LSP line/character of its first
    // character, and whether a declaration of the name sits exactly there.
    // `exact` (what rename may edit, plan.md §6.76 S1): the searched symbol
    // resolved exactly or to a declaration further down a scope around it
    // (ResolvedSymbol::proven), and this occurrence did too, or was found
    // only by its name but its definition (the guess) is in the searched
    // symbol's override family -- a use goes with what go-to-definition
    // takes it to. References and highlight list every occurrence.
    struct Occurrence {
        std::string path;
        int         line;
        int         character;
        bool        isDeclaration;
        bool        exact = true;
    };

    // The filtered occurrence set both references and rename use (rename
    // edits exactly what references reports in the project's own files).
    // `includeLibraries` also searches the attached library DBs' files
    // (SymbolDatabase::libraryFilePaths) -- references does, rename never
    // edits a library. The searched name is written to `*name`, and to
    // `*libraryDeclPath` the library file that declares it (for a method, its
    // override family's root; for a macro, any `define) when only an
    // attached library DB has that file, else "". `onlyCurrentFile` reads
    // and resolves only `curPath` (document highlight). std::nullopt if the
    // cursor isn't on a symbol that resolves to anything.
    // The library file that alone declares the symbol at the position
    // (findOccurrences' `libraryDeclPath`, without searching for
    // occurrences): a method's override family root, or a macro's `define,
    // in a file only an attached library DB has. "" when the project has
    // the declaration; nullopt when the position doesn't resolve. `*exact`
    // is false when it resolved only through the name-only fallback (not
    // ResolvedSymbol::proven).
    static std::optional<std::string> libraryDeclarationAt(
        SymbolDatabase& db, const std::string& curPath, unsigned line, unsigned character,
        const std::string& docText, std::string* name, bool* exact = nullptr);

    static std::optional<std::vector<Occurrence>> findOccurrences(
        SymbolDatabase& db, const std::string& curPath, unsigned line, unsigned character,
        const std::string& docText,
        const std::function<std::optional<std::string>(const std::string&)>& textForPath,
        std::string* name, bool includeLibraries, std::string* libraryDeclPath = nullptr,
        bool onlyCurrentFile = false, bool* targetExact = nullptr);
};
