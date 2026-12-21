#include "lint/lint_engine.h"

#include <algorithm>
#include <chrono>
#include <map>

namespace {

bool search(const LintPattern& p, const std::string& s, std::smatch* m = nullptr)
{
    if (!p.literal.empty() && s.find(p.literal) == std::string::npos) return false;
    if (m) return std::regex_search(s, *m, p.regex);
    return std::regex_search(s, p.regex);
}

// A row's type as written, without what PARAM_DEFAULT_VALUE_SEP appends.
std::string typeOf(const LintRow& r)
{
    const auto sep = r.detail.find(PARAM_DEFAULT_VALUE_SEP);
    return sep == std::string::npos ? r.detail : r.detail.substr(0, sep);
}

const std::vector<std::string>& scopeKindNames()
{
    static const std::vector<std::string> kinds{"Module",   "Interface", "Program",
                                                "Package",  "Class",     "Function",
                                                "Task",     "Sequence",  "Property"};
    return kinds;
}

bool isScopeKind(const std::string& k)
{
    const auto& ks = scopeKindNames();
    return std::find(ks.begin(), ks.end(), k) != ks.end();
}

// The file's scopes, for `within`: by qualified name, and by line span.
struct Scopes {
    struct Span {
        int line, endLine;
        size_t depth;
        std::string kind;
    };
    std::map<std::string, std::string> kindOf; // qualified name -> kind
    std::vector<Span> spans;

    explicit Scopes(const std::vector<LintRow>& rows)
    {
        for (const auto& r : rows) {
            if (!isScopeKind(r.kind)) continue;
            const std::string q = r.scope.empty() ? r.name : r.scope + "::" + r.name;
            kindOf.emplace(q, r.kind);
            if (r.endLine > 0)
                spans.push_back({r.line, r.endLine,
                                 static_cast<size_t>(std::count(q.begin(), q.end(), ':')), r.kind});
        }
    }
    // The kind of the innermost scope holding `line` ("" outside all).
    std::string at(int line) const
    {
        const Span* best = nullptr;
        for (const auto& s : spans)
            if (s.line <= line && line <= s.endLine &&
                (!best || s.depth > best->depth || (s.depth == best->depth && s.line > best->line)))
                best = &s;
        return best ? best->kind : "";
    }
    std::string ofScope(const std::string& scope) const
    {
        auto it = kindOf.find(scope);
        return it == kindOf.end() ? "" : it->second;
    }
};

bool withinOk(const LintRule& rule, const std::string& kind)
{
    return rule.within.empty() ||
           std::find(rule.within.begin(), rule.within.end(), kind) != rule.within.end();
}

// `text` with comments and string bodies blanked (`code`), or with all but
// comments blanked (`comments`); offsets unchanged.
std::string viewOf(const std::string& text, LintRule::Where where)
{
    if (where == LintRule::Where::Any) return text;
    std::string code = text, comments(text.size(), ' ');
    enum { Code, Line, Block, Str } st = Code;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const char n = i + 1 < text.size() ? text[i + 1] : '\0';
        if (c == '\n') {
            comments[i] = '\n';
            if (st == Line) st = Code;
            continue;
        }
        switch (st) {
        case Code:
            if (c == '/' && n == '/') st = Line;
            else if (c == '/' && n == '*') st = Block;
            else if (c == '"') { st = Str; continue; }
            else continue;
            code[i] = ' ';
            comments[i] = c;
            break;
        case Line:
            code[i] = ' ';
            comments[i] = c;
            break;
        case Block:
            code[i] = ' ';
            comments[i] = c;
            if (c == '*' && n == '/') {
                code[i + 1] = ' ';
                comments[i + 1] = '/';
                ++i;
                st = Code;
            }
            break;
        case Str:
            if (c == '\\' && n != '\0' && n != '\n') {
                code[i] = code[i + 1] = ' ';
                ++i;
            } else if (c == '"') {
                st = Code;
            } else {
                code[i] = ' ';
            }
            break;
        }
    }
    return where == LintRule::Where::Code ? code : comments;
}

} // namespace

std::string expandLintMessage(const std::string& message, const std::string& name,
                              const std::string& kind, const std::string& type,
                              const std::string& scope, const std::smatch* m)
{
    std::string out;
    for (size_t i = 0; i < message.size(); ++i) {
        if (message[i] == '{') {
            const size_t close = message.find('}', i);
            if (close != std::string::npos) {
                const std::string key = message.substr(i + 1, close - i - 1);
                std::optional<std::string> v;
                if (key == "name") v = name;
                else if (key == "kind") v = kind;
                else if (key == "type") v = type;
                else if (key == "scope") v = scope;
                else if (key == "match") v = m && !m->empty() ? (*m)[0].str() : name;
                else if (key.size() == 1 && key[0] >= '1' && key[0] <= '9')
                    v = m && static_cast<size_t>(key[0] - '0') < m->size()
                            ? (*m)[key[0] - '0'].str()
                            : "";
                if (v) {
                    out += *v;
                    i = close;
                    continue;
                }
            }
        }
        out += message[i];
    }
    return out;
}

bool lintWanted(const LintRuleSet& set, const std::string& path)
{
    return std::any_of(set.rules.begin(), set.rules.end(), [&](const LintRule& r) {
        return lintAppliesTo(path, set.baseDir, r.files, r.excludeFiles);
    });
}

std::vector<LintFinding> lintFile(const LintRuleSet& set, const LintInput& in, LintStats* stats)
{
    std::vector<LintFinding> out;
    std::vector<const LintRule*> rules;
    for (const auto& r : set.rules)
        if (lintAppliesTo(in.path, set.baseDir, r.files, r.excludeFiles)) rules.push_back(&r);
    if (rules.empty()) return out;
    const Scopes scopes(in.rows);
    using M = LintRule::Match;

    auto emit = [&](const LintRule& rule, int line, int col, int endCol, std::string msg) {
        svfront::ParseError d{line, col, std::move(msg)};
        d.severity = rule.severity;
        d.endColumn = endCol;
        out.push_back({std::move(d), rule.id});
    };

    for (const auto* rule : rules) {
        switch (rule->match) {
        case M::Declaration:
            for (const auto& r : in.rows) {
                if (!rule->kinds.empty() &&
                    std::find(rule->kinds.begin(), rule->kinds.end(), r.kind) == rule->kinds.end())
                    continue;
                if (r.name.empty() || r.name[0] == '@') continue; // an unnamed block
                if (!withinOk(*rule, scopes.ofScope(r.scope))) continue;
                const std::string type = typeOf(r);
                std::smatch m;
                if (rule->name && !search(*rule->name, r.name, &m)) continue;
                if (rule->type && !search(*rule->type, type)) continue;
                if (rule->scope && !search(*rule->scope, r.scope)) continue;
                emit(*rule, r.line, r.col, r.col + static_cast<int>(r.name.size()),
                     expandLintMessage(rule->message, r.name, r.kind, type, r.scope,
                                       rule->name ? &m : nullptr));
            }
            break;
        case M::Call:
        case M::Type:
            for (const auto& ref : rule->match == M::Call ? in.calls : in.types) {
                std::smatch m;
                if (rule->name && !search(*rule->name, ref.name, &m)) continue;
                if (rule->qualifier && !search(*rule->qualifier, ref.qualifier)) continue;
                if (!withinOk(*rule, scopes.at(ref.line))) continue;
                emit(*rule, ref.line, ref.col, ref.col + static_cast<int>(ref.name.size()),
                     expandLintMessage(rule->message, ref.name,
                                       rule->match == M::Call ? "call" : "type", "",
                                       ref.qualifier, rule->name ? &m : nullptr));
            }
            break;
        case M::Text:
            break; // below, all text rules together
        }
    }

    // Text rules: one view of the text per `in`, line by line, under the
    // per-file time limit (plan.md §6.50 S2).
    if (in.text) {
        const auto start = std::chrono::steady_clock::now();
        std::map<LintRule::Where, std::string> views;
        bool stopped = false;
        for (const auto* rule : rules) {
            if (rule->match != M::Text || stopped) continue;
            auto vit = views.find(rule->where);
            if (vit == views.end()) vit = views.emplace(rule->where, viewOf(*in.text, rule->where)).first;
            const std::string& view = vit->second;
            int lineNo = 0;
            for (size_t ls = 0; ls <= view.size();) {
                ++lineNo;
                size_t le = view.find('\n', ls);
                if (le == std::string::npos) le = view.size();
                if (le - ls <= kLintMaxLine && le > ls) {
                    const std::string line = view.substr(ls, le - ls);
                    if (rule->pattern->literal.empty() ||
                        line.find(rule->pattern->literal) != std::string::npos) {
                        std::smatch m;
                        if (std::regex_search(line, m, rule->pattern->regex) &&
                            withinOk(*rule, scopes.at(lineNo))) {
                            const int col = static_cast<int>(m.position(0));
                            const int len = std::max<int>(1, static_cast<int>(m.length(0)));
                            emit(*rule, lineNo, col, col + len,
                                 expandLintMessage(rule->message, m[0].str(), "text", "", "", &m));
                        }
                    }
                }
                if (le >= view.size()) break;
                ls = le + 1;
                if ((lineNo & 255) == 0 &&
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                              start)
                            .count() > kLintTextBudgetMs) {
                    stopped = true;
                    break;
                }
            }
        }
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count();
        if (stats) {
            stats->textMs = ms;
            stats->textStopped = stopped;
        }
        if (stopped) {
            svfront::ParseError d{1, 0,
                         "lint: the text rules stopped after " +
                             std::to_string(static_cast<int>(kLintTextBudgetMs)) +
                             " ms in this file; the rest of it isn't checked"};
            d.severity = 3;
            out.push_back({std::move(d), "lint-text-limit"});
        }
    }

    std::stable_sort(out.begin(), out.end(), [](const LintFinding& a, const LintFinding& b) {
        return std::tie(a.diag.line, a.diag.column) < std::tie(b.diag.line, b.diag.column);
    });
    return out;
}
