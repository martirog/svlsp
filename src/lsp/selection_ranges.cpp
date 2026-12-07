#include "selection_ranges.h"
#include "lsp/block_scanner.h"
#include "lsp/symbol_utils.h"
#include <algorithm>
#include <cctype>

namespace {

bool identChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

struct Span {
    size_t begin, end; // [begin, end)
};

} // namespace

lsp::TextDocument_SelectionRangeResult SelectionRangesProvider::getRanges(
    const lsp::SelectionRangeParams& params, const std::string& text)
{
    const std::string blanked = blankCommentsAndStrings(text);
    const size_t n = text.size();
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < n; ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    auto offsetOf = [&](int line, int col) {
        if (line < 0) return size_t{0};
        if (static_cast<size_t>(line) >= starts.size()) return n;
        return std::min(n, starts[static_cast<size_t>(line)] + static_cast<size_t>(col));
    };
    auto posOf = [&](size_t off) {
        const auto it = std::upper_bound(starts.begin(), starts.end(), off);
        const size_t line = static_cast<size_t>(it - starts.begin()) - 1;
        return lsp::Position{static_cast<lsp::uint>(line), static_cast<lsp::uint>(off - starts[line])};
    };
    auto trimmed = [&](size_t b, size_t e) {
        while (b < e && std::isspace(static_cast<unsigned char>(text[b]))) ++b;
        while (e > b && std::isspace(static_cast<unsigned char>(text[e - 1]))) --e;
        return Span{b, e};
    };

    // Bracket pairs, once.
    std::vector<Span> pairs;
    {
        std::vector<size_t> open;
        for (size_t i = 0; i < n; ++i) {
            const char c = blanked[i];
            if (c == '(' || c == '[' || c == '{') open.push_back(i);
            else if ((c == ')' || c == ']' || c == '}') && !open.empty()) {
                pairs.push_back({open.back(), i + 1});
                open.pop_back();
            }
        }
    }
    const auto blocks = scanBlocks(text);
    static const char* const kBoundaryWords[] = {"begin", "end", "fork", "join", "join_any",
                                                 "join_none", "else", "do"};
    auto boundaryWordEndingAt = [&](size_t e) {
        size_t b = e;
        while (b > 0 && identChar(blanked[b - 1])) --b;
        if (b == e) return false;
        const std::string w = blanked.substr(b, e - b);
        for (const char* k : kBoundaryWords)
            if (w == k) return true;
        return false;
    };

    lsp::Array<lsp::SelectionRange> out;
    for (const auto& pos : params.positions) {
        const size_t p = offsetOf(static_cast<int>(pos.line), static_cast<int>(pos.character));
        std::vector<Span> spans;

        // The word, then the dotted / `::` name.
        {
            size_t b = p, e = p;
            while (b > 0 && identChar(text[b - 1])) --b;
            while (e < n && identChar(text[e])) ++e;
            if (b < e) {
                spans.push_back({b, e});
                for (;;) {
                    if (b >= 2 && text[b - 1] == ':' && text[b - 2] == ':') b -= 2;
                    else if (b >= 1 && text[b - 1] == '.') b -= 1;
                    else break;
                    while (b > 0 && identChar(text[b - 1])) --b;
                }
                for (;;) {
                    size_t k = e;
                    if (k + 1 < n && text[k] == ':' && text[k + 1] == ':') k += 2;
                    else if (k < n && text[k] == '.') k += 1;
                    else break;
                    if (k >= n || !identChar(text[k])) break;
                    while (k < n && identChar(text[k])) ++k;
                    e = k;
                }
                spans.push_back({b, e});
            }
        }
        // Brackets: contents, then the pair.
        for (const auto& pr : pairs)
            if (pr.begin < p && p < pr.end) {
                spans.push_back(trimmed(pr.begin + 1, pr.end - 1));
                spans.push_back(pr);
            }
        // The statement: back to a `;` or a block word, on to the next `;`,
        // stepping out of the brackets the position is in (a `;` inside
        // other brackets doesn't count). No `;` before a block word: none.
        {
            size_t b = p;
            int depth = 0;
            while (b > 0) {
                const char c = blanked[b - 1];
                if (c == ')' || c == ']' || c == '}') ++depth;
                else if (c == '(' || c == '[' || c == '{') --depth;
                else if (depth <= 0 && c == ';') break;
                else if (depth <= 0 && !identChar(c) && boundaryWordEndingAt(b - 1))
                    break; // `begin x = 1;`: the word isn't the statement's
                --b;
            }
            size_t e = p;
            while (e > 0 && identChar(blanked[e - 1])) --e; // the word p is in
            depth = 0;
            bool found = false;
            for (; e < n; ++e) {
                const char c = blanked[e];
                if (c == '(' || c == '[' || c == '{') ++depth;
                else if (c == ')' || c == ']' || c == '}') --depth;
                else if (c == ';' && depth <= 0) {
                    found = true;
                    ++e;
                    break;
                } else if (depth <= 0 && identChar(c) && (e == 0 || !identChar(blanked[e - 1]))) {
                    size_t k = e;
                    while (k < n && identChar(blanked[k])) ++k;
                    if (k > p && boundaryWordEndingAt(k)) break;
                    e = k - 1;
                }
            }
            if (found) spans.push_back(trimmed(b, e));
        }
        // Blocks: the body (the lines between the opener's and the
        // closer's), then the block.
        for (const auto& bl : blocks) {
            const size_t b = offsetOf(bl.startLine, bl.startCol);
            const size_t e = offsetOf(bl.closeEndLine, bl.closeEndCol);
            if (!(b <= p && p <= e)) continue;
            if (bl.kind == TextBlock::Kind::Block || bl.kind == TextBlock::Kind::Conditional) {
                const size_t bodyB = offsetOf(bl.startLine + 1, 0);
                const size_t bodyE = offsetOf(bl.endLine, 0);
                if (bodyB < bodyE && bodyB <= p && p <= bodyE) spans.push_back(trimmed(bodyB, bodyE));
            }
            spans.push_back({b, e});
        }
        spans.push_back({0, n});

        // Innermost first; each must contain the one before and be larger.
        std::stable_sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) {
            return a.end - a.begin < b.end - b.begin;
        });
        std::vector<Span> chain;
        for (const auto& s : spans) {
            if (s.begin > p || s.end < p) continue;
            if (!chain.empty()) {
                const auto& last = chain.back();
                if (s.begin > last.begin || s.end < last.end) continue;
                if (s.begin == last.begin && s.end == last.end) continue;
            }
            chain.push_back(s);
        }
        if (chain.empty()) chain.push_back({p, p});
        // Linked outermost-in.
        std::unique_ptr<lsp::SelectionRange> parent;
        for (size_t k = chain.size(); k-- > 1;) {
            auto r = std::make_unique<lsp::SelectionRange>();
            r->range = {posOf(chain[k].begin), posOf(chain[k].end)};
            r->parent = std::move(parent);
            parent = std::move(r);
        }
        lsp::SelectionRange inner;
        inner.range = {posOf(chain[0].begin), posOf(chain[0].end)};
        inner.parent = std::move(parent);
        out.push_back(std::move(inner));
    }
    return out;
}
