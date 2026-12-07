#include "linked_editing.h"
#include "lsp/block_scanner.h"
#include "lsp/symbol_utils.h"
#include <cctype>

namespace {

bool identChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

struct Span {
    size_t begin, end;
};

} // namespace

lsp::TextDocument_LinkedEditingRangeResult LinkedEditingProvider::getRanges(const std::string& docText,
                                                                           lsp::Position pos)
{
    const std::string text = blankCommentsAndStrings(docText);
    const size_t n = text.size();
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < n; ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    auto offsetOf = [&](int line, int col) {
        return static_cast<size_t>(line) < starts.size()
                   ? std::min(n, starts[static_cast<size_t>(line)] + static_cast<size_t>(col))
                   : n;
    };
    auto posOf = [&](size_t off) {
        const auto it = std::upper_bound(starts.begin(), starts.end(), off);
        const size_t line = static_cast<size_t>(it - starts.begin()) - 1;
        return lsp::Position{static_cast<lsp::uint>(line), static_cast<lsp::uint>(off - starts[line])};
    };
    auto skipWs = [&](size_t i) {
        while (i < n && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        return i;
    };
    const size_t at = offsetOf(static_cast<int>(pos.line), static_cast<int>(pos.character));

    for (const auto& b : scanBlocks(docText)) {
        if (b.kind != TextBlock::Kind::Block) continue;
        const size_t open = offsetOf(b.startLine, b.startCol);
        const size_t closeKw = offsetOf(b.endLine, b.endCol);
        const size_t closeEnd = offsetOf(b.closeEndLine, b.closeEndCol);
        // The name: `begin : x` / `fork : x` after a colon; otherwise the
        // header's last identifier before its first `(`, `;`, `#`, `@`, `=`
        // or `extends`/`implements` (`function int C::f(` gives f).
        std::optional<Span> name;
        size_t i = open;
        while (i < n && identChar(text[i])) ++i; // the keyword
        if (b.opener == "begin" || b.opener == "fork") {
            size_t k = skipWs(i);
            if (k < n && text[k] == ':' && !(k + 1 < n && text[k + 1] == ':')) {
                k = skipWs(k + 1);
                size_t e = k;
                while (e < n && identChar(text[e])) ++e;
                if (e > k) name = Span{k, e};
            }
        } else if (b.opener == "module" || b.opener == "macromodule" || b.opener == "interface" ||
                   b.opener == "program" || b.opener == "package" || b.opener == "class" ||
                   b.opener == "function" || b.opener == "task" || b.opener == "covergroup" ||
                   b.opener == "property" || b.opener == "sequence" || b.opener == "clocking" ||
                   b.opener == "checker" || b.opener == "primitive" || b.opener == "config") {
            size_t k = i;
            for (; k < n; ++k) {
                const char c = text[k];
                if (c == '(' || c == ';' || c == '#' || c == '@' || c == '=') break;
                if (identChar(c) && !identChar(text[k - 1])) {
                    size_t e = k;
                    while (e < n && identChar(text[e])) ++e;
                    const std::string w = text.substr(k, e - k);
                    if (w == "extends" || w == "implements") break;
                    name = Span{k, e};
                    k = e - 1;
                }
            }
        }
        if (!name) continue;
        // The end label: `: x` after the closer keyword.
        std::optional<Span> label;
        size_t k = closeKw;
        while (k < n && identChar(text[k])) ++k;
        k = skipWs(k);
        if (k < closeEnd && text[k] == ':') {
            k = skipWs(k + 1);
            if (closeEnd > k) label = Span{k, closeEnd};
        }
        const bool onName = name->begin <= at && at <= name->end;
        const bool onLabel = label && label->begin <= at && at <= label->end;
        if (!onName && !onLabel) continue;
        lsp::LinkedEditingRanges r;
        r.ranges.push_back({posOf(name->begin), posOf(name->end)});
        if (label) {
            if (docText.compare(name->begin, name->end - name->begin, docText, label->begin,
                                label->end - label->begin) != 0)
                return nullptr;
            r.ranges.push_back({posOf(label->begin), posOf(label->end)});
        }
        r.wordPattern = "[A-Za-z_][A-Za-z0-9_$]*";
        return r;
    }
    return nullptr;
}
