#include "lint/lint_rules.h"

#include <lsp/json/json.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>

namespace {

uint64_t fnv1a(const std::string& s)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

// The 1-based line of the first `"id": "<id>"` in `text`, else of the
// `nth` `{` inside "rules"/"overrides" (best effort: a line to point at).
int lineOf(const std::string& text, const std::string& needle)
{
    const size_t at = needle.empty() ? std::string::npos : text.find(needle);
    if (at == std::string::npos) return 1;
    return 1 + static_cast<int>(std::count(text.begin(), text.begin() + at, '\n'));
}

// A substring every match of `re` contains: the longest run of plain
// characters at the top level of a pattern with no alternation, outside
// any group, class or quantified atom. "" when that can't be told.
std::string requiredLiteral(const std::string& re)
{
    if (re.find('|') != std::string::npos) return "";
    std::string best, cur;
    int depth = 0;
    auto flush = [&] {
        if (cur.size() > best.size()) best = cur;
        cur.clear();
    };
    for (size_t i = 0; i < re.size(); ++i) {
        const char c = re[i];
        if (c == '\\') {
            if (i + 1 >= re.size()) return best;
            const char e = re[i + 1];
            ++i;
            // An escaped punctuation character is itself; a class escape
            // (\b, \w, \d, \s, ...) ends the run.
            const bool literal = !std::isalnum(static_cast<unsigned char>(e));
            const bool quantified =
                i + 1 < re.size() && std::string_view("*+?{").find(re[i + 1]) != std::string::npos;
            if (depth == 0 && literal && !quantified) cur += e;
            else flush();
            continue;
        }
        if (c == '(' || c == '[') {
            flush();
            if (c == '[') { // skip the class
                size_t j = i + 1;
                if (j < re.size() && re[j] == '^') ++j;
                if (j < re.size() && re[j] == ']') ++j;
                while (j < re.size() && re[j] != ']') j += re[j] == '\\' ? 2 : 1;
                i = j;
            } else {
                ++depth;
            }
            continue;
        }
        if (c == ')') {
            flush();
            --depth;
            continue;
        }
        if (std::string_view("*+?{").find(c) != std::string::npos) {
            // The atom before is optional or repeated: drop it from the run.
            if (!cur.empty()) cur.pop_back();
            flush();
            if (c == '{')
                while (i < re.size() && re[i] != '}') ++i;
            continue;
        }
        if (std::string_view(".^$").find(c) != std::string::npos) {
            flush();
            continue;
        }
        if (depth == 0) cur += c;
    }
    flush();
    return best;
}

struct Reader {
    const lsp::json::Object& obj;
    std::string& error;

    const lsp::json::Value* get(const char* key) const { return obj.find(key); }

    std::optional<std::string> str(const char* key, bool required = false) const
    {
        const auto* v = get(key);
        if (!v) {
            if (required && error.empty()) error = std::string("missing \"") + key + "\"";
            return std::nullopt;
        }
        if (!v->isString()) {
            if (error.empty()) error = std::string("\"") + key + "\" must be a string";
            return std::nullopt;
        }
        return v->string();
    }

    std::vector<std::string> strings(const char* key) const
    {
        std::vector<std::string> out;
        const auto* v = get(key);
        if (!v) return out;
        if (v->isString()) return {v->string()};
        if (!v->isArray()) {
            if (error.empty())
                error = std::string("\"") + key + "\" must be a string or an array of strings";
            return out;
        }
        for (const auto& item : v->array()) {
            if (!item.isString()) {
                if (error.empty())
                    error = std::string("\"") + key + "\" must be a string or an array of strings";
                return {};
            }
            out.push_back(item.string());
        }
        return out;
    }

    std::optional<LintPattern> pattern(const char* key) const
    {
        auto text = str(key);
        if (!text) return std::nullopt;
        try {
            return LintPattern{*text, std::regex(*text, std::regex::ECMAScript | std::regex::optimize),
                               requiredLiteral(*text)};
        } catch (const std::regex_error& e) {
            if (error.empty()) error = std::string("\"") + key + "\": bad regex: " + e.what();
            return std::nullopt;
        }
    }
};

const std::set<std::string>& knownKinds()
{
    static const std::set<std::string> kinds{
        "Module", "Interface", "Program", "Package", "Class", "Function", "Task", "Signal",
        "Port", "Parameter", "Typedef", "EnumLiteral", "Member", "Genvar", "Block", "Instance",
        "Modport", "Clocking", "TypeParameter", "Covergroup", "Sequence", "Property", "Let",
        "Checker", "Constraint"};
    return kinds;
}

const std::set<std::string>& scopeKinds()
{
    static const std::set<std::string> kinds{"Module",   "Interface", "Program",
                                             "Package",  "Class",     "Function",
                                             "Task",     "Sequence",  "Property"};
    return kinds;
}

} // namespace

std::optional<int> severityFromName(const std::string& name)
{
    if (name == "error") return 1;
    if (name == "warning") return 2;
    if (name == "info" || name == "information") return 3;
    if (name == "hint") return 4;
    if (name == "off") return 0;
    return std::nullopt;
}

std::string publicSourceName(const std::string& storedSource)
{
    return storedSource == "compile" ? "syntax" : storedSource;
}

LintRuleSet parseLintRules(const std::string& text, const std::string& path,
                           const std::string& baseDir)
{
    LintRuleSet set;
    set.path = path;
    set.baseDir = baseDir;
    set.hash = fnv1a(text);
    lsp::json::Value root;
    try {
        root = lsp::json::parse(text);
    } catch (const std::exception& e) {
        set.problems.emplace_back(1, std::string("not valid JSON: ") + e.what());
        return set;
    }
    if (!root.isObject()) {
        set.problems.emplace_back(1, "the rules file must be a JSON object");
        return set;
    }
    const auto& top = root.object();

    std::set<std::string> ids;
    if (const auto* rules = top.find("rules")) {
        if (!rules->isArray()) {
            set.problems.emplace_back(lineOf(text, "\"rules\""), "\"rules\" must be an array");
        } else {
            int index = 0;
            for (const auto& item : rules->array()) {
                ++index;
                std::string error;
                if (!item.isObject()) {
                    set.problems.emplace_back(lineOf(text, "\"rules\""),
                                              "rule " + std::to_string(index) + ": not an object");
                    continue;
                }
                const Reader r{item.object(), error};
                LintRule rule;
                rule.id = r.str("id", true).value_or("");
                rule.line = lineOf(text, "\"" + rule.id + "\"");
                const std::string label =
                    rule.id.empty() ? "rule " + std::to_string(index) : "rule '" + rule.id + "'";
                if (!rule.id.empty() && !ids.insert(rule.id).second)
                    error = "duplicate id";
                if (const auto* en = r.get("enabled"); en && en->isBoolean() && !en->boolean())
                    continue;
                const std::string match = r.str("match", true).value_or("");
                if (match == "declaration") rule.match = LintRule::Match::Declaration;
                else if (match == "text") rule.match = LintRule::Match::Text;
                else if (match == "call") rule.match = LintRule::Match::Call;
                else if (match == "type") rule.match = LintRule::Match::Type;
                else if (error.empty() && !match.empty())
                    error = "\"match\" must be declaration, text, call or type";
                const std::string sev = r.str("severity").value_or("warning");
                const auto s = severityFromName(sev);
                if ((!s || *s == 0) && error.empty())
                    error = "\"severity\" must be error, warning, info or hint";
                rule.severity = s && *s ? *s : 2;
                rule.message = r.str("message", true).value_or("");
                rule.files = r.strings("files");
                rule.excludeFiles = r.strings("excludeFiles");
                rule.within = r.strings("within");
                for (const auto& w : rule.within)
                    if (!scopeKinds().count(w) && error.empty())
                        error = "\"within\": unknown scope kind '" + w + "'";
                rule.kinds = r.strings("kind");
                for (const auto& k : rule.kinds)
                    if (!knownKinds().count(k) && error.empty())
                        error = "\"kind\": unknown kind '" + k + "'";
                rule.name = r.pattern("name");
                rule.type = r.pattern("type");
                rule.scope = r.pattern("scope");
                rule.qualifier = r.pattern("qualifier");
                rule.pattern = r.pattern("pattern");
                if (const auto in = r.str("in")) {
                    if (*in == "code") rule.where = LintRule::Where::Code;
                    else if (*in == "comments") rule.where = LintRule::Where::Comments;
                    else if (*in == "any") rule.where = LintRule::Where::Any;
                    else if (error.empty()) error = "\"in\" must be code, comments or any";
                }
                if (error.empty()) {
                    using M = LintRule::Match;
                    if (rule.match == M::Text && !rule.pattern)
                        error = "a text rule needs \"pattern\"";
                    else if (rule.match != M::Text && rule.pattern)
                        error = "\"pattern\" is for text rules; use \"name\"";
                    else if ((rule.match == M::Call || rule.match == M::Type) && !rule.name &&
                             !rule.qualifier)
                        error = "a " + match + " rule needs \"name\" or \"qualifier\"";
                    else if (rule.match == M::Declaration && !rule.name && !rule.type &&
                             !rule.scope && rule.kinds.empty())
                        error = "a declaration rule needs \"kind\", \"name\", \"type\" or \"scope\"";
                }
                if (!error.empty()) {
                    set.problems.emplace_back(rule.line, label + ": " + error);
                    continue;
                }
                set.rules.push_back(std::move(rule));
            }
        }
    }

    if (const auto* overrides = top.find("overrides")) {
        if (!overrides->isArray()) {
            set.problems.emplace_back(lineOf(text, "\"overrides\""),
                                      "\"overrides\" must be an array");
        } else {
            int index = 0;
            for (const auto& item : overrides->array()) {
                ++index;
                const std::string label = "override " + std::to_string(index);
                const int line = lineOf(text, "\"overrides\"");
                std::string error;
                if (!item.isObject()) {
                    set.problems.emplace_back(line, label + ": not an object");
                    continue;
                }
                const Reader r{item.object(), error};
                LintOverride o;
                o.source = r.str("source").value_or("");
                o.rule = r.str("rule").value_or("");
                o.message = r.pattern("message");
                o.files = r.strings("files");
                o.excludeFiles = r.strings("excludeFiles");
                const auto sev = r.str("severity", true);
                const auto s = sev ? severityFromName(*sev) : std::nullopt;
                if (sev && !s && error.empty())
                    error = "\"severity\" must be error, warning, info, hint or off";
                o.severity = s.value_or(0);
                if (!error.empty()) {
                    set.problems.emplace_back(line, label + ": " + error);
                    continue;
                }
                set.overrides.push_back(std::move(o));
            }
        }
    }
    return set;
}

std::optional<LintRuleSet> loadLintRules(const std::string& path, const std::string& baseDir)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream ss;
    ss << in.rdbuf();
    return parseLintRules(ss.str(), path, baseDir);
}

std::string lintRulesPathFor(const std::string& configPath, const std::string& lintRulesKey)
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(configPath).parent_path();
    std::error_code ec;
    if (!lintRulesKey.empty()) {
        const fs::path p = fs::path(lintRulesKey).is_absolute() ? fs::path(lintRulesKey)
                                                                : dir / lintRulesKey;
        return p.lexically_normal().string();
    }
    const fs::path beside = dir / ".svlsp-lint.json";
    return fs::is_regular_file(beside, ec) ? beside.lexically_normal().string() : "";
}

bool globMatch(const std::string& glob, const std::string& path)
{
    // Iterative matcher with `**` (any characters, `/` included) and `*`
    // (any but `/`); `**/` also matches nothing.
    std::function<bool(size_t, size_t)> match = [&](size_t g, size_t p) -> bool {
        while (g < glob.size()) {
            if (glob.compare(g, 2, "**") == 0) {
                size_t next = g + 2;
                if (next < glob.size() && glob[next] == '/') {
                    if (match(next + 1, p)) return true; // `**/` as nothing
                }
                for (size_t k = p; k <= path.size(); ++k)
                    if (match(next, k)) return true;
                return false;
            }
            if (glob[g] == '*') {
                for (size_t k = p; k <= path.size(); ++k) {
                    if (match(g + 1, k)) return true;
                    if (k < path.size() && path[k] == '/') break;
                }
                return false;
            }
            if (p >= path.size()) return false;
            if (glob[g] != '?' && glob[g] != path[p]) return false;
            if (glob[g] == '?' && path[p] == '/') return false;
            ++g;
            ++p;
        }
        return p == path.size();
    };
    return match(0, 0);
}

bool lintAppliesTo(const std::string& path, const std::string& baseDir,
                   const std::vector<std::string>& files,
                   const std::vector<std::string>& excludeFiles)
{
    namespace fs = std::filesystem;
    const std::string rel = fs::path(path).lexically_relative(baseDir).generic_string();
    const bool under = !rel.empty() && rel.rfind("..", 0) != 0;
    auto any = [&](const std::vector<std::string>& globs) {
        return std::any_of(globs.begin(), globs.end(), [&](const std::string& g) {
            return fs::path(g).is_absolute() ? globMatch(g, path) : under && globMatch(g, rel);
        });
    };
    if (any(excludeFiles)) return false;
    if (files.empty()) return under; // D3: the project's own files
    return any(files);
}
