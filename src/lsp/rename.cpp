#include "rename.h"
#include "lsp/references.h"
#include "lsp/macro_resolution.h"
#include "lsp/sv_keywords.h"
#include "lsp/symbol_utils.h"
#include <lsp/error.h>
#include <cctype>

namespace {
// IEEE 1800 "simple identifier": [a-zA-Z_][a-zA-Z0-9_$]* -- `$` is legal
// mid-identifier (rare in practice) but never as the first character.
bool isValidSvIdentifier(const std::string& name)
{
    if (name.empty()) return false;
    unsigned char first = static_cast<unsigned char>(name[0]);
    if (!std::isalpha(first) && first != '_') return false;
    for (char c : name) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (!std::isalnum(uc) && c != '_' && c != '$')
            return false;
    }
    return true;
}

// Why a name found only by the name-only fallback isn't renamed.
std::string notResolved(const std::string& word)
{
    return "'" + word + "' could not be resolved here (an unknown type, package or "
           "class on the way to it), so a rename can't tell its uses from other '" +
           word + "'s";
}
} // namespace

lsp::TextDocument_RenameResult RenameProvider::getRename(
    const lsp::RenameParams& params, SymbolDatabase& db,
    const std::string& docText,
    const std::function<std::optional<std::string>(const std::string&)>& textForPath)
{
    if (!isValidSvIdentifier(params.newName)) {
        throw lsp::RequestError(lsp::MessageError::InvalidParams,
            "'" + params.newName + "' is not a valid SystemVerilog identifier");
    }

    std::string word, libraryDecl;
    bool exact = true;
    const auto occurrences = ReferencesProvider::findOccurrences(
        db, std::string{params.textDocument.uri.path()}, params.position.line,
        params.position.character, docText, textForPath, &word,
        /*includeLibraries=*/false, &libraryDecl, // a library is never edited
        /*onlyCurrentFile=*/false, &exact);
    if (!occurrences) return nullptr; // not a known symbol
    // A rename edits only what the resolver proved (plan.md §6.76 S1): not
    // a symbol found by its name alone, and not a use found that way.
    if (!exact) throw lsp::RequestError(lsp::MessageError::RequestFailed, notResolved(word));
    if (word == "new") {
        throw lsp::RequestError(lsp::MessageError::InvalidParams,
            "a class constructor is always named 'new' and can't be renamed");
    }
    // Renaming only the project's uses would leave them naming nothing (or,
    // for an override of a library method, no longer overriding it).
    if (!libraryDecl.empty()) {
        throw lsp::RequestError(lsp::MessageError::RequestFailed,
            "'" + word + "' is declared in the library file " + libraryDecl
            + ", which can't be edited");
    }

    lsp::Map<lsp::DocumentUri, lsp::Array<lsp::TextEdit>> changes;
    for (const auto& occ : *occurrences) {
        if (!occ.exact) continue;
        lsp::TextEdit edit;
        edit.range   = makeRange(occ.line + 1, occ.character, static_cast<int>(word.size()));
        edit.newText = params.newName;
        changes[clientUri(occ.path)].push_back(std::move(edit));
    }

    if (changes.empty()) return nullptr;

    lsp::WorkspaceEdit result;
    result.changes = std::move(changes);
    return result;
}

lsp::TextDocument_PrepareRenameResult RenameProvider::prepareRename(
    const lsp::PrepareRenameParams& params, SymbolDatabase& db, const std::string& docText)
{
    const unsigned line = params.position.line;
    const unsigned character = params.position.character;

    // The identifier around the cursor (a macro's name after its backtick).
    size_t lineStart = 0;
    for (unsigned l = 0; l < line; ++l) {
        lineStart = docText.find('\n', lineStart);
        if (lineStart == std::string::npos) return nullptr;
        ++lineStart;
    }
    size_t lineEnd = docText.find('\n', lineStart);
    if (lineEnd == std::string::npos) lineEnd = docText.size();
    const size_t at = lineStart + character;
    if (at > lineEnd) return nullptr;
    auto idChar = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
    };
    size_t b = at, e = at;
    while (b > lineStart && idChar(docText[b - 1])) --b;
    while (e < lineEnd && idChar(docText[e])) ++e;
    if (b == e || insideCommentOrString(docText, b)) return nullptr;
    const std::string word = docText.substr(b, e - b);

    const bool macro = b > lineStart && docText[b - 1] == '`';
    if (!macro && word == "new")
        throw lsp::RequestError(lsp::MessageError::RequestFailed,
            "a class constructor is always named 'new' and can't be renamed");
    if (!macro) {
        for (const auto& k : SV_KEYWORDS)
            if (k.text == word)
                throw lsp::RequestError(lsp::MessageError::RequestFailed,
                    "'" + word + "' is a SystemVerilog keyword");
        if (word[0] == '$')
            throw lsp::RequestError(lsp::MessageError::RequestFailed,
                "'" + word + "' is a system task or function");
    }
    std::string name;
    bool exact = true;
    const auto lib = ReferencesProvider::libraryDeclarationAt(
        db, std::string{params.textDocument.uri.path()}, line, static_cast<unsigned>(b - lineStart),
        docText, &name, &exact);
    if (!lib)
        throw lsp::RequestError(lsp::MessageError::RequestFailed,
            macro ? "no `define of '" + word + "' is known (a command-line or undefined macro)"
                  : "no declaration of '" + word + "' is known (a built-in or undeclared name)");
    if (name == "new")
        throw lsp::RequestError(lsp::MessageError::RequestFailed,
            "a class constructor is always named 'new' and can't be renamed");
    if (!exact) throw lsp::RequestError(lsp::MessageError::RequestFailed, notResolved(word));
    if (!lib->empty())
        throw lsp::RequestError(lsp::MessageError::RequestFailed,
            "'" + name + "' is declared in the library file " + *lib + ", which can't be edited");

    return lsp::PrepareRenameResult{lsp::PrepareRenameResult_Range_Placeholder{
        .range = makeRange(static_cast<int>(line) + 1, static_cast<int>(b - lineStart),
                           static_cast<int>(word.size())),
        .placeholder = word,
    }};
}
