#include "lsp/block_context.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>

namespace {

constexpr size_t WINDOW = 8192;

bool idChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }

void skipWsBack(const std::string& t, size_t& i)
{
    while (i > 0 && std::isspace(static_cast<unsigned char>(t[i - 1]))) --i;
}

// The identifier ending at `end` (exclusive) and its start.
std::string wordBefore(const std::string& t, size_t end, size_t* start = nullptr)
{
    size_t s = end;
    while (s > 0 && idChar(t[s - 1])) --s;
    if (start) *start = s;
    return t.substr(s, end - s);
}

// The opener matching the closer at t[close], nesting all three bracket
// kinds; npos when unbalanced.
size_t openerOf(const std::string& t, size_t close)
{
    std::string stack{t[close]};
    for (size_t i = close; i-- > 0;) {
        const char c = t[i];
        if (c == ')' || c == '}' || c == ']') stack.push_back(c);
        else if (c == '(' || c == '{' || c == '[') {
            const char want = c == '(' ? ')' : c == '{' ? '}' : ']';
            if (stack.back() != want) return std::string::npos;
            stack.pop_back();
            if (stack.empty()) return i;
        }
    }
    return std::string::npos;
}

std::string trim(std::string_view s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

// `t[from, to)` split at its top-level commas.
std::vector<std::string> splitTopLevel(const std::string& t, size_t from, size_t to)
{
    std::vector<std::string> out;
    int depth = 0;
    size_t start = from;
    for (size_t i = from; i < to; ++i) {
        const char c = t[i];
        if (c == '(' || c == '{' || c == '[') ++depth;
        else if (c == ')' || c == '}' || c == ']') --depth;
        else if (c == ',' && depth == 0) {
            out.push_back(trim(std::string_view(t).substr(start, i - start)));
            start = i + 1;
        }
    }
    out.push_back(trim(std::string_view(t).substr(start, to - start)));
    return out;
}

bool isStopWord(const std::string& w)
{
    static const std::array<std::string_view, 26> words{
        "begin",     "end",         "function",    "endfunction", "task",      "endtask",
        "class",     "endclass",    "module",      "endmodule",   "interface", "endinterface",
        "program",   "endprogram",  "package",     "endpackage",  "fork",      "join",
        "join_any",  "join_none",   "endgroup",    "endsequence", "endproperty",
        "initial",   "always",      "final"};
    return std::find(words.begin(), words.end(), w) != words.end();
}

// The chain ending just before the `.` at `dot` in the raw text, or nullopt.
std::optional<std::vector<ChainSegment>> chainBeforeDot(const std::string& raw, size_t dot)
{
    const auto pos = positionForOffset(raw, dot + 1);
    auto dc = dotCompletionContext(raw, pos.line, pos.character);
    if (!dc) return std::nullopt;
    return std::move(dc->segments);
}

} // namespace

bool isIteratorArrayMethod(const std::string& name)
{
    static const std::array<std::string_view, 17> methods{
        "find",   "find_index", "find_first", "find_first_index", "find_last", "find_last_index",
        "min",    "max",        "unique",     "unique_index",     "sum",       "product",
        "and",    "or",         "xor",        "sort",             "rsort"};
    return std::find(methods.begin(), methods.end(), name) != methods.end();
}

std::optional<std::vector<ChainSegment>> chainOfExpression(const std::string& expr)
{
    const std::string e = trim(expr);
    if (e.empty() || e.find('\n') != std::string::npos) return std::nullopt;
    const std::string text = e + ".";
    auto dc = dotCompletionContext(text, 0, static_cast<unsigned>(text.size()));
    if (!dc) return std::nullopt;
    // The whole expression must be the chain: segment 0 starts at 0.
    const auto& s0 = dc->segments.front();
    size_t start = 0;
    for (const auto& q : s0.qualifier) start += q.size() + 2;
    if (e.compare(start, s0.name.size(), s0.name) != 0) return std::nullopt;
    return std::move(dc->segments);
}

std::optional<BlockContext> blockContextAt(const std::string& raw, size_t offset)
{
    if (offset > raw.size()) return std::nullopt;
    const size_t base = offset > WINDOW ? offset - WINDOW : 0;
    // The window, comments and strings blanked (same offsets).
    const std::string t = blankCommentsAndStrings(raw.substr(base, offset - base));

    std::string closers; // unmatched closers met so far, innermost last
    int passed = 0;      // unmatched openers passed: blocks the cursor is in
    for (size_t i = t.size(); i-- > 0;) {
        const char c = t[i];
        if (c == ')' || c == '}' || c == ']') {
            closers.push_back(c);
            continue;
        }
        if (idChar(c)) {
            size_t s;
            const std::string w = wordBefore(t, i + 1, &s);
            if (closers.empty() && isStopWord(w) && (s == 0 || t[s - 1] != '`')) return std::nullopt;
            i = s; // the loop's --i lands before the word
            continue;
        }
        if (c != '(' && c != '{' && c != '[') continue;
        if (!closers.empty()) {
            closers.pop_back(); // a matched pair
            continue;
        }
        // An unmatched opener: the cursor is inside it.
        size_t j = i;
        skipWsBack(t, j);
        size_t ws;
        const std::string before = wordBefore(t, j, &ws);

        // What precedes a `with` at [ws, j): the inline constraint's call.
        auto inlineConstraint = [&](size_t withStart,
                                    std::vector<std::string> restricted) -> std::optional<BlockContext> {
            size_t k = withStart;
            skipWsBack(t, k);
            size_t nameEnd = k;
            if (k > 0 && t[k - 1] == ')') {
                const size_t p = openerOf(t, k - 1);
                if (p == std::string::npos) return std::nullopt;
                nameEnd = p;
                skipWsBack(t, nameEnd);
            }
            size_t ns;
            if (wordBefore(t, nameEnd, &ns) != "randomize") return std::nullopt;
            BlockContext ctx{BlockContext::Kind::InlineConstraint};
            ctx.restricted = std::move(restricted);
            if (ns > 0 && t[ns - 1] == '.') {
                auto chain = chainBeforeDot(raw, base + ns - 1);
                if (!chain) return std::nullopt;
                ctx.object = std::move(*chain);
            } else if (ns >= 2 && t[ns - 1] == ':' && t[ns - 2] == ':') {
                ctx.localOnly = true; // std::randomize
            }
            return ctx;
        };

        if (c == '{') {
            if (before == "with") return inlineConstraint(ws, {});
            if (j > 0 && t[j - 1] == ')') { // `with (a, b) {`
                const size_t p = openerOf(t, j - 1);
                if (p != std::string::npos) {
                    size_t k = p;
                    skipWsBack(t, k);
                    size_t kw;
                    if (wordBefore(t, k, &kw) == "with") {
                        auto ids = splitTopLevel(t, p + 1, j - 1);
                        if (ids.size() == 1 && ids[0].empty()) ids.clear();
                        return inlineConstraint(kw, std::move(ids));
                    }
                }
            }
            if (!before.empty()) {
                size_t k = ws;
                skipWsBack(t, k);
                if (wordBefore(t, k) == "constraint")
                    return BlockContext{BlockContext::Kind::Constraint};
            }
            ++passed;
            continue; // a nested `{`: `if (x) {`, `inside {`, a concatenation
        }
        if (c == '(') {
            if (before == "with") {
                size_t k = ws;
                skipWsBack(t, k);
                if (k > 0 && t[k - 1] == '}') {
                    BlockContext ctx{BlockContext::Kind::CoverBins};
                    ctx.iterator = "item";
                    return ctx;
                }
                std::string iter;
                size_t nameEnd = k;
                if (k > 0 && t[k - 1] == ')') {
                    const size_t p = openerOf(t, k - 1);
                    if (p == std::string::npos) return std::nullopt;
                    iter = trim(std::string_view(t).substr(p + 1, k - 1 - (p + 1)));
                    nameEnd = p;
                    skipWsBack(t, nameEnd);
                }
                size_t ns;
                const std::string method = wordBefore(t, nameEnd, &ns);
                if (method == "randomize") // the restricted list itself
                    return inlineConstraint(ws, {});
                if (!isIteratorArrayMethod(method) || ns == 0 || t[ns - 1] != '.')
                    return std::nullopt;
                auto chain = chainBeforeDot(raw, base + ns - 1);
                if (!chain) return std::nullopt;
                BlockContext ctx{BlockContext::Kind::ArrayMethod};
                ctx.array = std::move(*chain);
                ctx.iterator = iter.empty() ? "item" : iter;
                return ctx;
            }
            if (!before.empty() && ws > 0 && t[ws - 1] == '`') {
                // A macro call: its arguments, up to the matching `)`.
                size_t end = offset;
                int depth = passed; // the blocks inside the argument still open
                const size_t limit = std::min(raw.size(), offset + WINDOW);
                const std::string tail = blankCommentsAndStrings(raw.substr(offset, limit - offset));
                bool closed = false;
                for (size_t q = 0; q < tail.size(); ++q) {
                    const char d = tail[q];
                    if (d == '(' || d == '{' || d == '[') ++depth;
                    else if (d == ')' || d == '}' || d == ']') {
                        if (depth-- == 0) {
                            end = offset + q;
                            closed = true;
                            break;
                        }
                    }
                }
                if (!closed) end = offset;
                const std::string blanked = t + tail;
                const size_t open = i, cursor = t.size();
                BlockContext ctx{BlockContext::Kind::MacroArg};
                ctx.macro = before;
                // Each argument's raw text at the blanked one's offsets.
                size_t from = open + 1;
                int d2 = 0;
                for (size_t q = open + 1; q <= end - base; ++q) {
                    const char e = q < blanked.size() ? blanked[q] : ')';
                    if (e == '(' || e == '{' || e == '[') ++d2;
                    else if ((e == ')' || e == '}' || e == ']') && d2 > 0) --d2;
                    else if ((e == ',' && d2 == 0) || q == end - base) {
                        ctx.args.push_back(trim(std::string_view(raw).substr(base + from, q - from)));
                        if (cursor > q) ++ctx.argIndex;
                        from = q + 1;
                    }
                }
                return ctx;
            }
            ++passed;
            continue;
        }
        ++passed; // `[`: an index or a range; keep going.
    }
    return std::nullopt;
}

namespace {
std::optional<size_t> randomizedArgumentAt(const MacroLookup& lookup, const std::string& macro,
                                           size_t argIndex, int depth)
{
    if (depth > 8) return std::nullopt;
    const auto m = lookup(macro);
    if (!m || argIndex >= m->params.size()) return std::nullopt;
    const std::string& f = m->params[argIndex];
    const std::string body = blankCommentsAndStrings(m->body);
    auto paramIndex = [&](const std::string& name) -> std::optional<size_t> {
        for (size_t i = 0; i < m->params.size(); ++i)
            if (m->params[i] == name) return i;
        return std::nullopt;
    };
    auto wordAt = [&](size_t i) {
        size_t e = i;
        while (e < body.size() && idChar(body[e])) ++e;
        return body.substr(i, e - i);
    };
    auto skipWs = [&](size_t& i) {
        while (i < body.size() && std::isspace(static_cast<unsigned char>(body[i]))) ++i;
    };

    // `G.randomize(...) with F`.
    for (size_t at = body.find("randomize"); at != std::string::npos;
         at = body.find("randomize", at + 1)) {
        if ((at > 0 && idChar(body[at - 1]) && body[at - 1] != '$') ||
            (at + 9 < body.size() && idChar(body[at + 9])))
            continue;
        size_t k = at + 9;
        skipWs(k);
        if (k < body.size() && body[k] == '(') {
            int d = 0;
            for (; k < body.size(); ++k) {
                if (body[k] == '(') ++d;
                else if (body[k] == ')' && --d == 0) break;
            }
            ++k;
            skipWs(k);
        }
        if (wordAt(k) != "with") continue;
        k += 4;
        skipWs(k);
        if (wordAt(k) != f) continue;
        if (at == 0 || body[at - 1] != '.') continue;
        size_t gs;
        const std::string g = wordBefore(body, at - 1, &gs);
        if (g.empty() || (gs > 0 && (body[gs - 1] == '.' || body[gs - 1] == '`'))) continue;
        if (auto i = paramIndex(g)) return i;
    }

    // `` `N(..., F, ...) ``.
    for (size_t at = body.find('`'); at != std::string::npos; at = body.find('`', at + 1)) {
        const std::string n = wordAt(at + 1);
        if (n.empty()) continue;
        size_t k = at + 1 + n.size();
        skipWs(k);
        if (k >= body.size() || body[k] != '(') continue;
        const size_t close = [&] {
            int d = 0;
            for (size_t q = k; q < body.size(); ++q) {
                if (body[q] == '(' || body[q] == '{' || body[q] == '[') ++d;
                else if ((body[q] == ')' || body[q] == '}' || body[q] == ']') && --d == 0)
                    return q;
            }
            return std::string::npos;
        }();
        if (close == std::string::npos) continue;
        const auto args = splitTopLevel(body, k + 1, close);
        for (size_t i = 0; i < args.size(); ++i) {
            if (args[i] != f) continue;
            const auto j = randomizedArgumentAt(lookup, n, i, depth + 1);
            if (j && *j < args.size())
                if (auto own = paramIndex(args[*j])) return own;
        }
    }
    return std::nullopt;
}
} // namespace

std::optional<size_t> randomizedArgument(const MacroLookup& lookup, const std::string& macro,
                                         size_t argIndex)
{
    return randomizedArgumentAt(lookup, macro, argIndex, 0);
}

namespace {
// The last whole word `word` starting before `end` in `t`, npos if none.
size_t lastWordBefore(const std::string& t, std::string_view word, size_t end)
{
    for (size_t pos = end; pos > 0;) {
        const size_t at = t.rfind(word, pos - 1);
        if (at == std::string::npos) return std::string::npos;
        const bool startOk = at == 0 || !idChar(t[at - 1]);
        const bool endOk = at + word.size() >= t.size() || !idChar(t[at + word.size()]);
        if (startOk && endOk && at + word.size() <= end) return at;
        if (at == 0) return std::string::npos;
        pos = at;
    }
    return std::string::npos;
}
} // namespace

std::optional<CoverageLevel> coverageLevelAt(const std::string& text, size_t offset)
{
    offset = std::min(offset, text.size());
    const size_t open = lastWordBefore(text, "covergroup", offset);
    if (open == std::string::npos) return std::nullopt;
    const size_t close = lastWordBefore(text, "endgroup", offset);
    if (close != std::string::npos && close > open) return std::nullopt;
    const size_t from = open + std::string_view("covergroup").size();
    const std::string body = blankCommentsAndStrings(text.substr(from, offset - from));

    bool headerDone = false;
    int braces = 0, parens = 0;
    uint8_t statement = COV_COVERGROUP; // what the current top-level item is
    uint8_t opened = COV_COVERGROUP;    // what the open top-level `{` belongs to
    for (size_t i = 0; i < body.size();) {
        const char c = body[i];
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            size_t j = i;
            while (j < body.size() && idChar(body[j])) ++j;
            if (headerDone && braces == 0 && parens == 0) {
                const std::string_view w(body.data() + i, j - i);
                if (w == "coverpoint") statement = COV_COVERPOINT;
                else if (w == "cross") statement = COV_CROSS;
            }
            i = j;
            continue;
        }
        if (c == '(') ++parens;
        else if (c == ')' && parens > 0) --parens;
        else if (c == '{' && parens == 0) {
            if (braces++ == 0) opened = statement;
        } else if (c == '}' && parens == 0 && braces > 0) {
            if (--braces == 0) statement = COV_COVERGROUP;
        } else if (c == ';' && braces == 0 && parens == 0) {
            headerDone = true;
            statement = COV_COVERGROUP;
        }
        ++i;
    }
    if (!headerDone || parens > 0) return std::nullopt;
    if (braces == 0) return COV_COVERGROUP;
    if (braces == 1 && opened != COV_COVERGROUP) return static_cast<CoverageLevel>(opened);
    return std::nullopt; // inside a bins value list, or a brace of no coverpoint/cross
}
