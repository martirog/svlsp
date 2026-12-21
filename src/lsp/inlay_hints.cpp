#include "inlay_hints.h"
#include "lsp/signature_help.h"
#include "lsp/symbol_utils.h"
#include <algorithm>
#include <cctype>

namespace {

size_t offsetOf(const std::vector<size_t>& starts, const std::string& text, lsp::Position p)
{
    if (p.line >= starts.size()) return text.size();
    size_t end = text.find('\n', starts[p.line]);
    if (end == std::string::npos) end = text.size();
    return std::min(starts[p.line] + p.character, end);
}

} // namespace

lsp::TextDocument_InlayHintResult InlayHintsProvider::getHints(const lsp::InlayHintParams& params,
                                                              SymbolDatabase& db,
                                                              const std::string& docText)
{
    const std::string path{params.textDocument.uri.path()};
    const std::string text = blankCommentsAndStrings(docText);
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    const size_t from = offsetOf(starts, text, params.range.start);
    const size_t to   = offsetOf(starts, text, params.range.end);
    auto posOf = [&](size_t off) {
        const auto it = std::upper_bound(starts.begin(), starts.end(), off);
        const size_t line = static_cast<size_t>(it - starts.begin()) - 1;
        return lsp::Position{static_cast<lsp::uint>(line), static_cast<lsp::uint>(off - starts[line])};
    };

    lsp::Array<lsp::InlayHint> hints;
    // A call that opens before the range may have arguments in it: start
    // at the outermost `(` still open at `from`.
    size_t scan = from;
    {
        int depth = 0;
        for (size_t i = from; i > 0 && from - i < 4096; --i) {
            const char c = text[i - 1];
            if (c == ')') ++depth;
            else if (c == '(' && --depth < 0) {
                scan = i - 1;
                depth = 0;
            } else if (c == ';' && depth == 0) break;
        }
    }
    // Every `(` first; the calls' names resolved in one batch (one
    // resolver, each file's scopes read once).
    std::vector<std::pair<size_t, SignatureHelpProvider::Formals>> parens;
    std::vector<std::pair<unsigned, unsigned>> callNames;
    for (size_t p = scan; p < to && p < text.size(); ++p) {
        if (text[p] != '(') continue;
        auto formals = SignatureHelpProvider::formalsAtParen(db, path, text, p, false);
        if (!formals) continue;
        if (formals->callName) callNames.emplace_back(formals->callName->line, formals->callName->character);
        parens.emplace_back(p, std::move(*formals));
    }
    const auto callees = callNames.empty()
                             ? std::vector<std::optional<ResolvedSymbol>>{}
                             : resolveSymbolsAt(db, path, text, callNames);
    size_t nextCallee = 0;
    for (auto& [p, f] : parens) {
        if (f.callName) {
            auto names = SignatureHelpProvider::formalsOfCall(db, path, text, f, callees[nextCallee++]);
            if (!names) continue;
            f.names = std::move(*names);
        }
        const auto* formals = &f;
        if (formals->names.empty()) continue;
        // The arguments: top-level commas up to the matching `)`.
        size_t argStart = p + 1;
        size_t index = 0;
        int depth = 0;
        auto hintArg = [&](size_t a, size_t b) {
            while (a < b && std::isspace(static_cast<unsigned char>(text[a]))) ++a;
            while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1]))) --b;
            if (index >= formals->names.size() || a == b || a < from || a >= to) return;
            if (text[a] == '.') return; // named
            const std::string& name = formals->names[index];
            if (text.compare(a, b - a, name) == 0) return; // D1
            lsp::InlayHint h;
            h.position = posOf(a);
            h.label = name + ":";
            h.kind = lsp::InlayHintKind::Parameter;
            h.paddingRight = true;
            hints.push_back(std::move(h));
        };
        size_t q = p + 1;
        for (; q < text.size(); ++q) {
            const char c = text[q];
            if (c == '(' || c == '[' || c == '{') ++depth;
            else if (c == ')' || c == ']' || c == '}') {
                if (depth-- == 0) break;
            } else if (c == ',' && depth == 0) {
                hintArg(argStart, q);
                argStart = q + 1;
                ++index;
            } else if (c == ';' && depth == 0 && !formals->macro) {
                break; // unbalanced: an unfinished call
            }
        }
        if (q < text.size() && text[q] == ')') hintArg(argStart, q);
    }
    return hints;
}
