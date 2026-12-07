#include "block_scanner.h"
#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace {

bool identStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool identChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

const std::unordered_map<std::string, std::vector<std::string>>& closers()
{
    static const std::unordered_map<std::string, std::vector<std::string>> m{
        {"begin", {"end"}},
        {"fork", {"join", "join_any", "join_none"}},
        {"case", {"endcase"}}, {"casex", {"endcase"}}, {"casez", {"endcase"}},
        {"randcase", {"endcase"}},
        {"module", {"endmodule"}}, {"macromodule", {"endmodule"}},
        {"interface", {"endinterface"}}, {"program", {"endprogram"}},
        {"package", {"endpackage"}}, {"class", {"endclass"}},
        {"function", {"endfunction"}}, {"task", {"endtask"}},
        {"covergroup", {"endgroup"}}, {"property", {"endproperty"}},
        {"sequence", {"endsequence"}}, {"clocking", {"endclocking"}},
        {"generate", {"endgenerate"}}, {"specify", {"endspecify"}},
        {"checker", {"endchecker"}}, {"config", {"endconfig"}},
        {"primitive", {"endprimitive"}}, {"table", {"endtable"}},
    };
    return m;
}

bool isCloser(const std::string& w)
{
    static const std::vector<std::string> all = [] {
        std::vector<std::string> v;
        for (const auto& [o, cs] : closers())
            for (const auto& c : cs)
                if (std::find(v.begin(), v.end(), c) == v.end()) v.push_back(c);
        return v;
    }();
    return std::find(all.begin(), all.end(), w) != all.end();
}

struct Open {
    std::string word;
    int line, col;
};

} // namespace

std::vector<TextBlock> scanBlocks(const std::string& text)
{
    std::vector<TextBlock> out;
    std::vector<Open> stack;           // keyword blocks
    std::vector<Open> conds;           // `ifdef regions: the current branch's start
    std::vector<std::string> stmt;     // the words since the last `;` or block keyword
    // Per line: what it holds outside whitespace -- for the runs.
    enum LineKind { Other, Empty, LineComment, Import, Include };
    std::vector<LineKind> lines{Empty};
    std::vector<bool> lineHasCode{false};

    int line = 0, col = 0;
    size_t i = 0;
    const size_t n = text.size();
    auto advance = [&](size_t k) {
        for (size_t e = std::min(n, i + k); i < e; ++i) {
            if (text[i] == '\n') {
                ++line;
                col = 0;
                lines.push_back(Empty);
                lineHasCode.push_back(false);
            } else {
                ++col;
            }
        }
    };
    // A line's kind is its first token's.
    auto markCode = [&](LineKind k = Other) {
        if (!lineHasCode[static_cast<size_t>(line)]) lines[static_cast<size_t>(line)] = k;
        lineHasCode[static_cast<size_t>(line)] = true;
    };
    auto has = [&](std::initializer_list<const char*> ws) {
        for (const auto& s : stmt)
            for (const char* w : ws)
                if (s == w) return true;
        return false;
    };
    auto nextNonSpace = [&](size_t from) {
        while (from < n && std::isspace(static_cast<unsigned char>(text[from]))) ++from;
        return from;
    };

    while (i < n) {
        const char c = text[i];
        if (c == '/' && i + 1 < n && text[i + 1] == '/') {
            if (!lineHasCode[static_cast<size_t>(line)]) {
                lines[static_cast<size_t>(line)] = LineComment;
                lineHasCode[static_cast<size_t>(line)] = true;
            }
            while (i < n && text[i] != '\n') advance(1);
            continue;
        }
        if (c == '/' && i + 1 < n && text[i + 1] == '*') {
            const int l0 = line, c0 = col;
            markCode();
            advance(2);
            while (i < n && !(text[i] == '*' && i + 1 < n && text[i + 1] == '/')) advance(1);
            advance(2);
            if (line > l0) {
                TextBlock b;
                b.kind = TextBlock::Kind::Comment;
                b.startLine = l0; b.startCol = c0;
                b.endLine = b.closeEndLine = line;
                b.endCol = b.closeEndCol = col;
                out.push_back(b);
            }
            continue;
        }
        if (c == '"') {
            markCode();
            advance(1);
            while (i < n && text[i] != '"' && text[i] != '\n') advance(text[i] == '\\' ? 2 : 1);
            advance(1);
            continue;
        }
        if (c == '`' && i + 1 < n && identStart(text[i + 1])) {
            size_t e = i + 1;
            while (e < n && identChar(text[e])) ++e;
            const std::string d = text.substr(i + 1, e - i - 1);
            const int l0 = line, c0 = col;
            if (d == "define") {
                // The body, with its continuations.
                while (i < n && text[i] != '\n') {
                    if (text[i] == '\\' && i + 1 < n && text[i + 1] == '\n') advance(2);
                    else advance(1);
                }
                continue;
            }
            markCode(d == "include" ? Include : Other);
            advance(e - i);
            if (d == "ifdef" || d == "ifndef") {
                conds.push_back({"`" + d, l0, c0});
            } else if ((d == "elsif" || d == "else" || d == "endif") && !conds.empty()) {
                TextBlock b;
                b.kind = TextBlock::Kind::Conditional;
                b.opener = conds.back().word;
                b.startLine = conds.back().line; b.startCol = conds.back().col;
                b.endLine = l0; b.endCol = c0;
                b.closeEndLine = line; b.closeEndCol = col;
                out.push_back(b);
                if (d == "endif") conds.pop_back();
                else conds.back() = {"`" + d, l0, c0};
            }
            continue;
        }
        if (identStart(c) || c == '\\') {
            size_t e = i;
            if (c == '\\') { // escaped identifier
                while (e < n && !std::isspace(static_cast<unsigned char>(text[e]))) ++e;
            } else {
                while (e < n && identChar(text[e])) ++e;
            }
            const std::string w = text.substr(i, e - i);
            const int l0 = line, c0 = col;
            markCode(w == "import" ? Import : Other);
            advance(e - i);
            if (c == '\\') { stmt.push_back(w); continue; }

            if (auto it = closers().find(w); it != closers().end()) {
                bool opens = true;
                const std::string prev = stmt.empty() ? "" : stmt.back();
                if (w == "function" || w == "task")
                    opens = !has({"extern", "pure", "import", "export", "with"});
                else if (w == "class")
                    opens = prev != "typedef";
                else if (w == "interface")
                    opens = prev != "virtual" && text.compare(nextNonSpace(i), 5, "class") != 0 &&
                            !(nextNonSpace(i) < n && text[nextNonSpace(i)] == '.');
                else if (w == "fork")
                    opens = prev != "disable" && prev != "wait";
                else if (w == "property" || w == "sequence")
                    opens = !has({"assert", "assume", "cover", "restrict", "expect"});
                else if (w == "clocking") {
                    // `default clocking cb;` names one declared elsewhere.
                    size_t k = nextNonSpace(i);
                    while (k < n && identChar(text[k])) ++k;
                    k = nextNonSpace(k);
                    opens = !(k < n && text[k] == ';');
                } else if (w == "module" || w == "program")
                    opens = !has({"extern"});
                if (opens) {
                    stack.push_back({w, l0, c0});
                    stmt.clear();
                    continue;
                }
                stmt.push_back(w);
                continue;
            }
            if (isCloser(w)) {
                // The nearest opener this closes; those above it are left open.
                for (size_t k = stack.size(); k-- > 0;) {
                    const auto& cs = closers().at(stack[k].word);
                    if (std::find(cs.begin(), cs.end(), w) == cs.end()) continue;
                    TextBlock b;
                    b.opener = stack[k].word;
                    b.startLine = stack[k].line; b.startCol = stack[k].col;
                    b.endLine = l0; b.endCol = c0;
                    // `: label`
                    size_t q = nextNonSpace(i);
                    if (q < n && text[q] == ':' && !(q + 1 < n && text[q + 1] == ':')) {
                        size_t r = nextNonSpace(q + 1);
                        if (r < n && identStart(text[r])) {
                            while (r < n && identChar(text[r])) ++r;
                            advance(r - i);
                        }
                    }
                    b.closeEndLine = line; b.closeEndCol = col;
                    out.push_back(b);
                    stack.resize(k);
                    break;
                }
                stmt.clear();
                continue;
            }
            stmt.push_back(w);
            continue;
        }
        if (!std::isspace(static_cast<unsigned char>(c))) markCode();
        if (c == ';') stmt.clear();
        advance(1);
    }

    // Runs of 2+ lines: line comments, imports, includes.
    std::vector<size_t> starts{0};
    for (size_t x = 0; x < n; ++x)
        if (text[x] == '\n') starts.push_back(x + 1);
    for (size_t l = 0; l < lines.size();) {
        const LineKind k = lines[l];
        size_t e = l;
        while (e + 1 < lines.size() && lines[e + 1] == k) ++e;
        if ((k == LineComment || k == Import || k == Include) && e > l) {
            TextBlock b;
            b.kind = k == LineComment ? TextBlock::Kind::Comment : TextBlock::Kind::Imports;
            b.startLine = static_cast<int>(l);
            b.endLine = b.closeEndLine = static_cast<int>(e);
            // The last line's end.
            const size_t pos = starts[e];
            const size_t eol = text.find('\n', pos);
            b.endCol = b.closeEndCol =
                static_cast<int>((eol == std::string::npos ? text.size() : eol) - pos);
            out.push_back(b);
        }
        l = e + 1;
    }
    return out;
}
