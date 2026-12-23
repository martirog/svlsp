#include <svfront/sv_preprocessor.h>
#include <svfront/path_names.h>
#include <svfront/content_hash.h>
#include <svfront/file_utils.h>
#include <svfront/compiler_directive_stripper.h>
#include <svfront/doc_comment.h>
#include <svfront/keywords.h>
#include <algorithm>
#include <cassert>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <ostream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <set>

namespace svfront {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Internal types
// ---------------------------------------------------------------------------

struct MacroDef {
    bool isFunctionLike{false};
    std::vector<std::string> params{};
    // Parallel to `params`; nullopt means that parameter has no default and
    // must be supplied at every invocation (e.g. `define M(A, B=default_expr)).
    std::vector<std::optional<std::string>> defaults{};
    std::string body{};
    // An inherited macro's `define (plan.md §6.43); empty otherwise.
    std::string file{};
    int line{0};
};

// The macros defined at a point of the compile. With inherited macros
// (plan.md §6.43), it also notes each lookup of a name the compile hasn't
// defined or undefined itself (nor cleared all, with `undefineall): the
// result depends on what the files before it left for that name.
class MacroMap {
public:
    struct Tracking {
        std::unordered_set<std::string> touched; // defined / undefined here
        bool cleared{false};                     // `undefineall seen
        std::map<std::string, MacroRead> reads;
    };

    const MacroDef* find(const std::string& name) const
    {
        const auto it = m_map.find(name);
        const MacroDef* def = it == m_map.end() ? nullptr : &it->second;
        if (m_tracking && !m_tracking->cleared && !m_tracking->touched.count(name) &&
            !m_tracking->reads.count(name))
            m_tracking->reads.emplace(
                name, def ? MacroRead{fingerprint(name, *def), def->file, def->line} : MacroRead{});
        return def;
    }
    size_t count(const std::string& name) const { return find(name) ? 1 : 0; }
    void set(const std::string& name, MacroDef def)
    {
        if (m_tracking) m_tracking->touched.insert(name);
        m_map[name] = std::move(def);
    }
    void erase(const std::string& name)
    {
        if (m_tracking) m_tracking->touched.insert(name);
        m_map.erase(name);
    }
    void clear()
    {
        if (m_tracking) m_tracking->cleared = true;
        m_map.clear();
    }
    // A starting macro: neither a definition of the compile's nor a lookup.
    void seed(const std::string& name, MacroDef def) { m_map[name] = std::move(def); }
    void track(Tracking* t) { m_tracking = t; }
    const std::unordered_map<std::string, MacroDef>& all() const { return m_map; }

    static std::string fingerprint(const std::string& name, const MacroDef& def)
    {
        MacroRecord r{name, def.body, 0};
        r.isFunctionLike = def.isFunctionLike;
        r.params = def.params;
        r.defaults = def.defaults;
        return macroFingerprint(r);
    }

private:
    std::unordered_map<std::string, MacroDef> m_map;
    Tracking* m_tracking{nullptr};
};

struct CondEntry {
    bool active;    // should the current branch emit code?
    bool seenTrue;  // has any branch in this block been active?
    bool inElse;    // are we past `else?
    std::string file{};  // where the `ifdef / `ifndef is ("" = the compiled file)
    int line{0};
    int column{0};
    int endColumn{0};
};

struct Ctx {
    MacroMap macros{};
    std::vector<CondEntry> condStack{};
    std::vector<PreprocessorError> errors{};
    // Open `begin_keywords regions (IEEE 1800-2017 22.14), across includes.
    int keywordDepth = 0;
    // Messages from macro expansion and `define parsing, which don't know
    // the line; processSource gives them its position (pendingAt).
    std::vector<std::string> pending{};
    std::vector<std::string> includeStack{}; // cycle detection
    const std::vector<std::string>& includePaths;
    std::ostream* progressLog{nullptr}; // real-time `include` progress, see sv_preprocessor.h
    std::string output{};
    std::vector<MacroRecord> macroRecords{};
    std::unordered_map<std::string, MacroRecord> lastDefine{}; // by name (plan.md §6.43)
    std::vector<SourceLine> sourceMap{};
    std::vector<IncludeSite> includeSites{};
    std::vector<IncludeDirective> includeDirectives{};
    std::vector<ProtectedRegion> protectedRegions{}; // included files' (plan.md §6.41)

    void error(PreprocessorError::Kind kind, std::string message, const std::string& file,
               int line, int column, int endColumn) {
        errors.push_back({std::move(message), file, line, column, endColumn, kind});
    }
    // The pending messages, as errors at `file` `line`, over `text` (that
    // line's text) from its first non-blank character to the end of its
    // code. An undefined macro is MacroUndefined, the rest Other.
    void pendingAt(const std::string& file, int line, std::string_view text);

    bool isOutputting() const {
        for (const auto& e : condStack) if (!e.active) return false;
        return true;
    }
};

// ---------------------------------------------------------------------------
// String / scan helpers
// ---------------------------------------------------------------------------

static bool isIdentChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

static std::string_view trimSV(std::string_view sv) {
    size_t l = sv.find_first_not_of(" \t");
    if (l == std::string_view::npos) return {};
    size_t r = sv.find_last_not_of(" \t\r");
    return sv.substr(l, r - l + 1);
}

// Where the `//` comment of the line `sv` starts (npos: none), skipping
// string literals and `/* */` comments (plan.md §6.39 P1). `inBlock`, when
// given, says whether the line starts inside a `/* */` comment and is set
// to whether it ends inside one; a `//` inside a block comment is comment
// text. A `" stringification marker doesn't open a string.
static size_t lineCommentPos(std::string_view sv, bool* inBlock = nullptr) {
    bool block = inBlock && *inBlock;
    bool str   = false;
    size_t result = std::string_view::npos;
    for (size_t i = 0; i < sv.size(); ++i) {
        const char c = sv[i];
        if (block) {
            if (c == '*' && i + 1 < sv.size() && sv[i + 1] == '/') { block = false; ++i; }
            continue;
        }
        if (str) {
            if (c == '\\') ++i;
            else if (c == '"') str = false;
            continue;
        }
        if (c == '"' && (i == 0 || sv[i - 1] != '`')) { str = true; continue; }
        if (c == '/' && i + 1 < sv.size()) {
            if (sv[i + 1] == '/') { result = i; break; }
            if (sv[i + 1] == '*') { block = true; ++i; }
        }
    }
    if (inBlock) *inBlock = block;
    return result;
}

static std::string_view stripLineComment(std::string_view sv) {
    size_t pos = lineCommentPos(sv);
    return pos == std::string_view::npos ? sv : trimSV(sv.substr(0, pos));
}

// `sv` up to a `//` comment, untrimmed: offsets into it are offsets into `sv`.
static std::string_view codeOf(std::string_view sv) {
    return sv.substr(0, lineCommentPos(sv));
}

// Where the `/* */` comment that `sv` starts inside ends: the offset just
// past its `*/`, npos if it doesn't end on this line.
static size_t blockCommentEnd(std::string_view sv) {
    const size_t pos = sv.find("*/");
    return pos == std::string_view::npos ? pos : pos + 2;
}

// Splits `line` into a macro-expandable code portion and a literal trailing
// `// comment` portion (comment includes the "//" itself and everything
// after — kept verbatim, never macro-expanded). A "//" inside a string
// literal or a `/* */` comment on the line doesn't start one.
void Ctx::pendingAt(const std::string& file, int line, std::string_view text) {
    const std::string_view code = codeOf(text);
    const size_t first = code.find_first_not_of(" \t");
    const size_t last = code.find_last_not_of(" \t\r");
    const int column = first == std::string_view::npos ? 0 : static_cast<int>(first);
    const int endColumn = last == std::string_view::npos ? column : static_cast<int>(last + 1);
    for (auto& m : pending) {
        const auto kind = m.rfind("undefined macro `", 0) == 0
            ? PreprocessorError::Kind::MacroUndefined
            : PreprocessorError::Kind::Other;
        error(kind, std::move(m), file, line, column, endColumn);
    }
    pending.clear();
}

static std::pair<std::string_view, std::string_view> splitLineComment(std::string_view line) {
    size_t pos = lineCommentPos(line);
    if (pos == std::string_view::npos) return {line, {}};
    return {line.substr(0, pos), line.substr(pos)};
}

static std::string readIdent(const std::string& src, size_t& i) {
    size_t start = i;
    while (i < src.size() && isIdentChar(src[i])) ++i;
    return src.substr(start, i - start);
}

static void skipSpaces(const std::string& src, size_t& i) {
    while (i < src.size() && (src[i] == ' ' || src[i] == '\t')) ++i;
}

// An argument, trimmed -- but one that ends in an escaped identifier keeps
// a space after it, which ends the name (LRM 5.6.1): `M(\a+b )` into
// `wire n;` gives `wire \a+b ;`, not the name `\a+b;`.
static std::string trimmedArg(const std::string& cur) {
    std::string arg(trimSV(cur));
    const size_t lastSpace = arg.find_last_of(" \t");
    if (arg.find('\\', lastSpace == std::string::npos ? 0 : lastSpace) != std::string::npos)
        arg += ' ';
    return arg;
}

// Parse function-like invocation args (src[i] must equal '(' on entry).
// Returns trimmed arg strings; i is left after the closing ')'.
static std::vector<std::string> parseInvokeArgs(const std::string& src, size_t& i) {
    assert(i < src.size() && src[i] == '(');
    ++i; // skip '('
    int depth = 1;
    bool inString = false;
    std::string cur;
    std::vector<std::string> args;
    while (i < src.size() && depth > 0) {
        char c = src[i++];
        if (inString) {
            cur += c;
            if (c == '\\' && i < src.size()) { cur += src[i++]; continue; }
            if (c == '"') inString = false;
            continue;
        }
        if (c == '\\') {
            // An escaped identifier: its `,` `(` `)` are part of the name,
            // up to the white space that ends it.
            cur += c;
            while (i < src.size() && !std::isspace(static_cast<unsigned char>(src[i])))
                cur += src[i++];
            continue;
        }
        if      (c == '"') { inString = true; cur += c; }
        else if (c == '(' || c == '{' || c == '[') { ++depth; cur += c; }
        else if (c == ')' || c == '}' || c == ']') { if (--depth > 0) cur += c; }
        else if (c == ',' && depth == 1) { args.push_back(trimmedArg(cur)); cur.clear(); }
        else    cur += c;
    }
    // Only push the last segment if the arg list was non-empty (avoid phantom empty arg
    // for zero-param macros like `FOO())
    std::string last = trimmedArg(cur);
    if (!last.empty() || !args.empty()) args.push_back(last);
    return args;
}

// ---------------------------------------------------------------------------
// Macro expansion
// ---------------------------------------------------------------------------

// Resolves the token-paste operator (``): deletes each `` `` `` occurrence and any
// immediately adjacent horizontal whitespace, splicing the surrounding text together.
// Must run over a macro body (post parameter-substitution for function-like macros)
// before expandStr's backtick-scan sees that text, so that (a) a pasted fragment that
// forms a new macro-invocation name (e.g. `` `uvm_pack_``TYPE``(...) ``) is seen as one
// already-spliced identifier, and (b) any `` `" `` stringification markers appearing
// later in the same text are unaffected -- `` and `" are lexically distinct (two
// backticks vs. backtick+quote), so this pass can't misfire on them. Does not attempt
// to expand an adjacent nested macro invocation before pasting (matches C's `##`,
// which pastes the literal token text) -- no real SV source pastes across an
// unexpanded nested invocation, so this is not handled.
static std::string resolveTokenPaste(const std::string& src) {
    std::string result;
    result.reserve(src.size());
    size_t i = 0;
    while (i < src.size()) {
        if (src[i] == '`' && i + 1 < src.size() && src[i + 1] == '`') {
            i += 2;
            while (!result.empty() && (result.back() == ' ' || result.back() == '\t')) result.pop_back();
            while (i < src.size() && (src[i] == ' ' || src[i] == '\t')) ++i;
            continue;
        }
        result += src[i++];
    }
    return result;
}

// Replace bare parameter identifiers in `body` with the corresponding arg
// values. In SV (as in C), macro params appear as plain identifiers in the
// body — not as backtick tokens — so this step is separate from expandStr.
static std::string substituteParams(const std::string& body,
                                     const std::vector<std::string>& params,
                                     const std::vector<std::string>& args) {
    if (params.empty()) return body;
    std::string result;
    size_t i = 0;
    while (i < body.size()) {
        // Only identifier-start chars (alpha or _) begin a substitution candidate
        if (!std::isalpha(static_cast<unsigned char>(body[i])) && body[i] != '_') {
            result += body[i++];
            continue;
        }
        size_t start = i;
        while (i < body.size() && isIdentChar(body[i])) ++i;
        std::string ident = body.substr(start, i - start);
        bool found = false;
        for (size_t k = 0; k < params.size(); ++k) {
            if (params[k] == ident) { result += args[k]; found = true; break; }
        }
        if (!found) result += ident;
    }
    return result;
}

static std::string expandStr(const std::string& src, const MacroMap& macros,
                              std::vector<std::string>& errors, int depth,
                              std::vector<ColShift>* colShifts = nullptr);

// The conditional directives in a macro body (plan.md §6.35 P4): `ifdef /
// `ifndef / `elsif / `else / `endif, evaluated when `name` is expanded,
// against the macros defined there, as simulators do -- only the active
// branches' text is kept. A body is one line (backslash continuations are
// spliced), so a directive is followed by more text on the same line: each
// becomes one space. String literals are text; a `" stringification marker
// is copied through.
static std::string evalConditionals(const std::string& body, const std::string& name,
                                    const MacroMap& macros, std::vector<std::string>& errors) {
    static constexpr std::string_view kDirectives[] = {"ifdef", "ifndef", "elsif", "else",
                                                       "endif"};
    auto directiveAt = [&](size_t i) -> std::string_view {
        for (std::string_view d : kDirectives)
            if (body.compare(i + 1, d.size(), d) == 0 &&
                (i + 1 + d.size() >= body.size() || !isIdentChar(body[i + 1 + d.size()])))
                return d;
        return {};
    };
    bool any = false;
    for (size_t i = body.find('`'); i != std::string::npos; i = body.find('`', i + 1))
        if (!directiveAt(i).empty()) { any = true; break; }
    if (!any) return body;

    const std::string where = " in the body of macro `" + name + "`";
    std::vector<CondEntry> stack;
    auto emitting = [&] {
        for (const auto& e : stack) if (!e.active) return false;
        return true;
    };
    // The macro name after `ifdef / `ifndef / `elsif; "" (an error) if none.
    auto readName = [&](size_t& i, std::string_view dir) {
        while (i < body.size() && (body[i] == ' ' || body[i] == '\t')) ++i;
        std::string n;
        while (i < body.size() && isIdentChar(body[i])) n += body[i++];
        if (n.empty()) errors.push_back("`" + std::string(dir) + " without a macro name" + where);
        return n;
    };

    std::string out;
    size_t i = 0;
    while (i < body.size()) {
        const char c = body[i];
        if (c == '"') {  // a string literal, to its closing quote
            size_t j = i + 1;
            while (j < body.size() && body[j] != '"') j += body[j] == '\\' ? 2 : 1;
            j = std::min(j + 1, body.size());
            if (emitting()) out.append(body, i, j - i);
            i = j;
            continue;
        }
        if (c != '`') {
            if (emitting()) out += c;
            ++i;
            continue;
        }
        const std::string_view dir = directiveAt(i);
        if (dir.empty()) {  // a macro invocation, `" or ``: expanded later
            if (emitting()) out += c;
            ++i;
            if (i < body.size() && body[i] == '"') {
                if (emitting()) out += '"';
                ++i;
            }
            continue;
        }
        i += 1 + dir.size();
        if (dir == "ifdef" || dir == "ifndef") {
            const std::string n = readName(i, dir);
            const bool defined = !n.empty() && macros.count(n) > 0;
            const bool active = !n.empty() && (dir == "ifdef" ? defined : !defined);
            stack.push_back({active, active, false});
        } else if (dir == "elsif") {
            const std::string n = readName(i, dir);
            if (stack.empty()) {
                errors.push_back("`elsif without `ifdef" + where);
            } else if (stack.back().inElse) {
                errors.push_back("`elsif after `else" + where);
            } else {
                auto& top = stack.back();
                top.active = !top.seenTrue && !n.empty() && macros.count(n) > 0;
                top.seenTrue = top.seenTrue || top.active;
            }
        } else if (dir == "else") {
            if (stack.empty()) {
                errors.push_back("`else without `ifdef" + where);
            } else if (stack.back().inElse) {
                errors.push_back("duplicate `else" + where);
            } else {
                auto& top = stack.back();
                top.inElse = true;
                top.active = !top.seenTrue;
            }
        } else {  // endif
            if (stack.empty()) errors.push_back("`endif without `ifdef" + where);
            else stack.pop_back();
        }
        out += ' ';
    }
    if (!stack.empty()) errors.push_back("unterminated `ifdef/`ifndef" + where);
    return out;
}

static std::string expandMacroCall(const std::string& name,
                                    const std::string& src, size_t& i,
                                    const MacroMap& macros,
                                    std::vector<std::string>& errors, int depth) {
    if (depth > 32) {
        errors.push_back("macro expansion depth exceeded (recursive macro?)");
        return "";
    }
    const MacroDef* found = macros.find(name);
    if (!found) {
        errors.push_back("undefined macro `" + name + "`");
        return "";
    }
    const MacroDef& def = *found;

    if (!def.isFunctionLike) {
        return expandStr(resolveTokenPaste(evalConditionals(def.body, name, macros, errors)),
                         macros, errors, depth + 1);
    }

    // Function-like: expect '(' next (after optional spaces)
    skipSpaces(src, i);
    if (i >= src.size() || src[i] != '(') {
        errors.push_back("function-like macro `" + name + "` invoked without arguments");
        return "";
    }
    std::vector<std::string> args = parseInvokeArgs(src, i);
    if (args.size() > def.params.size()) {
        errors.push_back("macro `" + name + "`: expected at most " +
                         std::to_string(def.params.size()) + " args, got " +
                         std::to_string(args.size()));
        return "";
    }
    // An empty argument takes the parameter's default, if it has one, and
    // is empty text otherwise (IEEE 1800-2017 22.5.1; plan.md §6.39 P4).
    for (size_t k = 0; k < args.size(); ++k)
        if (args[k].empty() && k < def.defaults.size() && def.defaults[k].has_value())
            args[k] = *def.defaults[k];
    // Any params beyond the supplied args must have a default value.
    for (size_t k = args.size(); k < def.params.size(); ++k) {
        if (k < def.defaults.size() && def.defaults[k].has_value()) {
            args.push_back(*def.defaults[k]);
        } else {
            errors.push_back("macro `" + name + "`: missing required argument `" +
                             def.params[k] + "`");
            return "";
        }
    }
    // Step 1: replace bare param identifiers in the body with arg text
    std::string substituted = substituteParams(def.body, def.params, args);
    // Step 2: keep the active branches of the body's conditionals (plan.md
    // §6.35 P4), as the macros stand at this use.
    substituted = evalConditionals(substituted, name, macros, errors);
    // Step 3: resolve token-pasting, then expand any backtick macro invocations
    // in the substituted body
    return expandStr(resolveTokenPaste(substituted), macros, errors, depth + 1);
}

// Stringification (`"). `src[i]` must be the backtick of a `` `" `` marker
// on entry. Scans for the matching closing `` `" ``, macro-expands the text
// between the two markers (so a stringified macro parameter, already
// substituted by substituteParams before expandStr runs, or a nested macro
// invocation, resolves before quoting), backslash-escapes any `"`/`\` in the
// result so it forms a valid string literal, and wraps it in real double
// quotes. Token-pasting (` `` `) inside a stringification span is not
// supported (see the class doc comment) -- only plain text and further
// macro invocations are handled.
static std::optional<std::string> tryStringify(const std::string& src, size_t& i,
                                                 const MacroMap& macros,
                                                 std::vector<std::string>& errors, int depth) {
    size_t closeAt = std::string::npos;
    for (size_t j = i + 2; j + 1 < src.size(); ++j) {
        if (src[j] == '`' && src[j + 1] == '"') { closeAt = j; break; }
    }
    if (closeAt == std::string::npos) return std::nullopt;

    std::string inner = src.substr(i + 2, closeAt - (i + 2));
    std::string expandedInner = expandStr(inner, macros, errors, depth + 1);
    std::string escaped;
    escaped.reserve(expandedInner.size());
    for (char c : expandedInner) {
        if (c == '\\' || c == '"') escaped += '\\';
        escaped += c;
    }
    i = closeAt + 2; // skip the closing `"
    return '"' + escaped + '"';
}

static std::string expandStr(const std::string& src, const MacroMap& macros,
                              std::vector<std::string>& errors, int depth,
                              std::vector<ColShift>* colShifts) {
    std::string result;
    size_t i = 0;
    int delta = 0; // cumulative output->original column delta, top-level calls only
    while (i < src.size()) {
        if (src[i] == '"') {
            // A string literal is text: no macro is expanded inside it
            // (IEEE 1800-2017 22.5.1). One left open runs to the end.
            size_t j = i + 1;
            while (j < src.size() && src[j] != '"') j += src[j] == '\\' ? 2 : 1;
            j = std::min(j + 1, src.size());
            result.append(src, i, j - i);
            i = j;
            continue;
        }
        if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            // A comment is text too (plan.md §6.39 P1). One left open runs
            // to the end (the caller tracks it into the next line).
            const size_t end = src.find("*/", i + 2);
            const size_t j = end == std::string::npos ? src.size() : end + 2;
            result.append(src, i, j - i);
            i = j;
            continue;
        }
        if (src[i] != '`') { result += src[i++]; continue; }
        size_t invocationStart = i;
        if (i + 1 < src.size() && src[i + 1] == '"') {
            auto stringified = tryStringify(src, i, macros, errors, depth);
            if (!stringified) {
                errors.push_back("unterminated stringification `\"");
                result += src.substr(i);
                i = src.size();
                break;
            }
            result += *stringified;
            if (colShifts) {
                int invocationLen = static_cast<int>(i - invocationStart);
                int replacementLen = static_cast<int>(stringified->size());
                delta += invocationLen - replacementLen;
                colShifts->push_back({static_cast<int>(result.size()), delta});
            }
            continue;
        }
        ++i; // skip backtick
        if (i >= src.size() || !isIdentChar(src[i])) { result += '`'; continue; }
        std::string name = readIdent(src, i);
        std::string expansion = expandMacroCall(name, src, i, macros, errors, depth);
        result += expansion;
        // Record a column-drift breakpoint at the point right after the
        // replacement text so later columns on this line (in the caller's
        // original line, not a recursively-expanded macro body) can be
        // mapped back. Only meaningful for the top-level per-line call —
        // recursive calls into a macro's own body pass colShifts == nullptr.
        if (colShifts) {
            int invocationLen = static_cast<int>(i - invocationStart);
            int replacementLen = static_cast<int>(expansion.size());
            delta += invocationLen - replacementLen;
            colShifts->push_back({static_cast<int>(result.size()), delta});
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// `define parsing
// ---------------------------------------------------------------------------

struct ParsedMacro {
    std::string name;
    std::string body;
    size_t      nameOffset; // offset of the name within `rest`
    bool        isFunctionLike;
    std::vector<std::string> params;
    std::vector<std::optional<std::string>> defaults;
};

// `rest` is everything after "`define". Returns {name, body} on success, nullopt on error.
static std::optional<ParsedMacro> parseMacroDefinition(std::string_view rest, MacroMap& macros,
                                                        std::vector<std::string>& errors) {
    std::string line(rest);
    size_t i = 0;
    skipSpaces(line, i);
    const size_t nameOffset = i;
    std::string name = readIdent(line, i);
    if (name.empty()) { errors.push_back("`define: missing macro name"); return std::nullopt; }

    MacroDef def;
    // Function-like: '(' immediately after name with no intervening space
    if (i < line.size() && line[i] == '(') {
        def.isFunctionLike = true;
        ++i; // skip '('
        while (i < line.size() && line[i] != ')') {
            skipSpaces(line, i);
            std::string param = readIdent(line, i);
            if (param.empty()) {
                // Unrecognized character where a parameter name was expected
                // (e.g. a stray token) -- bail out rather than looping forever
                // without making progress through `line`.
                errors.push_back("`define: malformed parameter list for `" + name + "`");
                break;
            }
            def.params.push_back(param);
            skipSpaces(line, i);
            // Optional default value: NAME=expr, up to the next top-level
            // ',' or ')' (nested parens in the default, e.g. a function call
            // like `RO=uvm_get_report_object()`, don't end it early).
            std::optional<std::string> defaultVal;
            if (i < line.size() && line[i] == '=') {
                ++i; // skip '='
                skipSpaces(line, i);
                // A string literal is skipped whole: `D_ = ","` (plan.md
                // §6.39 P5); `{}` and `[]` nest like `()`.
                size_t start = i;
                int parenDepth = 0;
                while (i < line.size() &&
                       !(parenDepth == 0 && (line[i] == ',' || line[i] == ')'))) {
                    const char c = line[i];
                    if (c == '"') {
                        ++i;
                        while (i < line.size() && line[i] != '"') i += line[i] == '\\' ? 2 : 1;
                        i = std::min(i + 1, line.size());
                        continue;
                    }
                    if (c == '(' || c == '{' || c == '[') ++parenDepth;
                    else if (c == ')' || c == '}' || c == ']') --parenDepth;
                    ++i;
                }
                defaultVal = std::string(trimSV(std::string_view(line).substr(start, i - start)));
            }
            def.defaults.push_back(std::move(defaultVal));
            skipSpaces(line, i);
            if (i < line.size() && line[i] == ',') ++i;
        }
        if (i < line.size()) ++i; // skip ')'
    }
    skipSpaces(line, i);
    def.body = std::string(stripLineComment(std::string_view(line).substr(i)));
    ParsedMacro parsed{name, def.body, nameOffset, def.isFunctionLike, def.params, def.defaults};
    macros.set(name, std::move(def));
    return parsed;
}

// The doc comment of the `define on 1-based `defineLine` of `lines`
// (plan.md §6.31): the block of `//` lines and whole-line `/* */` comments
// directly above it, same rules as SvTreeWalker's declaration docs.
static std::string macroDocAbove(const std::vector<std::string>& lines, int defineLine) {
    std::vector<std::string> comments;
    for (int i = defineLine - 2; i >= 0;) {
        const std::string_view t = trimSV(lines[i]);
        if (t.substr(0, 2) == "//") {
            comments.emplace_back(t);
            --i;
            continue;
        }
        if (t.size() < 2 || t.substr(t.size() - 2) != "*/") break;
        int first = i;
        while (first >= 0 && trimSV(lines[first]).find("/*") == std::string_view::npos) --first;
        if (first < 0 || trimSV(lines[first]).substr(0, 2) != "/*") break;
        std::string block;
        for (int j = first; j <= i; ++j) block += std::string(trimSV(lines[j])) + "\n";
        block.pop_back();
        comments.push_back(block);
        i = first - 1;
    }
    std::reverse(comments.begin(), comments.end());
    return cleanDocComment(comments);
}

// ---------------------------------------------------------------------------
// Multi-line macro invocations (no backslash continuation)
// ---------------------------------------------------------------------------

// Real SV sources (UVM in particular) commonly split a function-like macro
// invocation's argument list across several physical lines purely via open
// parens/braces, with no trailing '\' -- unlike `define bodies, which the
// LRM requires to use backslash-continuation. Scans `line` for invocations
// of macros already known to be function-like in `macros`, and reports
// whether the *last* such invocation's argument-list depth (paren/brace/
// bracket, string-literal aware, mirroring parseInvokeArgs) is still open
// at end of line -- i.e. more physical lines must be appended before the
// line can be handed to expandStr.
static bool hasUnterminatedInvocation(const std::string& line, const MacroMap& macros) {
    size_t i = 0;
    while (i < line.size()) {
        if (line[i] == '"') {  // a string literal is text
            ++i;
            while (i < line.size() && line[i] != '"') i += line[i] == '\\' ? 2 : 1;
            ++i;
            continue;
        }
        if (line[i] == '/' && i + 1 < line.size() && line[i + 1] == '*') {  // so is a comment
            const size_t end = line.find("*/", i + 2);
            if (end == std::string::npos) return false;
            i = end + 2;
            continue;
        }
        if (line[i] != '`') { ++i; continue; }
        ++i;
        if (i >= line.size() || !isIdentChar(line[i])) continue;
        std::string name = readIdent(line, i);
        const MacroDef* def = macros.find(name);
        if (!def || !def->isFunctionLike) continue;
        size_t j = i;
        skipSpaces(line, j);
        if (j >= line.size() || line[j] != '(') continue;
        int depth = 0;
        bool inString = false;
        for (; j < line.size(); ++j) {
            char c = line[j];
            if (inString) {
                if (c == '\\' && j + 1 < line.size()) { ++j; continue; }
                if (c == '"') inString = false;
                continue;
            }
            if      (c == '"') inString = true;
            else if (c == '(' || c == '{' || c == '[') ++depth;
            else if (c == ')' || c == '}' || c == ']') { --depth; if (depth == 0) break; }
        }
        if (depth > 0) return true; // ran off the end of the line still open
        i = j + 1; // continue scanning for further invocations on this line
    }
    return false;
}

// ---------------------------------------------------------------------------
// Include resolution
// ---------------------------------------------------------------------------

static void processSource(const std::string& source, const std::string& filepath,
                           Ctx& ctx, int depth);

std::string resolveInclude(const std::string& name, const std::string& currentFile,
                           const std::vector<std::string>& includeDirs) {
    // Search list: dir of the current file, then the include dirs.
    std::vector<std::string> search;
    if (!currentFile.empty()) {
        fs::path p(currentFile);
        if (p.has_parent_path()) search.push_back(p.parent_path().string());
    }
    for (const auto& d : includeDirs) search.push_back(d);

    // An absolute name is taken as is. A relative one is never tried against
    // the working directory: the server's (or --build-db's) cwd is arbitrary,
    // and a hit there names the file relative to it, which providers later
    // absolutize against a different cwd. Canonical, so neither `./`, `../`
    // nor a symlink gives one file two names (plan.md §6.40 D6).
    if (fs::path(name).is_absolute())
        return fs::exists(name) ? pathnames::canonical(name) : std::string{};
    for (const auto& dir : search) {
        auto candidate = fs::path(dir) / name;
        if (fs::exists(candidate)) return pathnames::canonical(candidate.string());
    }
    return {};
}

// `includer`/`line`: where the directive is (IncludeSite); `column` /
// `endColumn`: its extent on that line, for the errors.
static void processInclude(const std::string& filename, const std::string& currentFile,
                            const std::string& includer, int line, int column, int endColumn,
                            Ctx& ctx, int depth) {
    using Kind = PreprocessorError::Kind;
    auto fail = [&](Kind kind, std::string message) {
        ctx.error(kind, "`include: " + std::move(message), includer, line, column, endColumn);
    };
    if (depth > 16) {
        fail(Kind::IncludeDepth, "depth limit exceeded (cycle?)");
        return;
    }

    const std::string found = resolveInclude(filename, currentFile, ctx.includePaths);
    if (std::none_of(ctx.includeDirectives.begin(), ctx.includeDirectives.end(),
                     [&](const IncludeDirective& d) {
                         return d.fromFile == currentFile && d.name == filename;
                     }))
        ctx.includeDirectives.push_back({filename, currentFile, found});

    if (found.empty()) {
        fail(Kind::IncludeNotFound, "cannot find \"" + filename + "\"");
        return;
    }

    // A file may be read again while it is being read: an include guard
    // makes the second visit skip its body, as in a simulator. A third
    // entry means the second visit reached the same `include again, so
    // nothing guards it.
    if (std::count(ctx.includeStack.begin(), ctx.includeStack.end(), found) >= 2) {
        fail(Kind::IncludeCycle, "cycle detected for \"" + found + "\"");
        return;
    }

    // Stat before reading: a change after this moves the mtime away from
    // what is recorded (IncludeSite::statNs).
    const int64_t statNs = nowNs();
    const auto stat = statFile(found);
    std::ifstream f(found);
    if (!f.is_open()) {
        fail(Kind::IncludeUnreadable, "cannot open \"" + found + "\"");
        return;
    }
    std::ostringstream ss;
    ss << f.rdbuf();

    // Pass 1 (`__FILE__`/`__LINE__` substitution + metadata-directive strip)
    // only ever runs once, on the top-level file, before pass 2 begins.
    // Included files reach here as raw, unstripped text, so run pass 1 on
    // each one now -- otherwise `__FILE__`/`__LINE__` inside an included
    // file are never resolved and fall through to pass 2 as literal,
    // undefined macro invocations. Line count is preserved (stripped
    // directives become blank lines), so the source map stays valid.
    auto stripped = CompilerDirectiveStripper::strip(ss.str(), found);
    // Once per file, as its include site.
    if (std::none_of(ctx.protectedRegions.begin(), ctx.protectedRegions.end(),
                     [&](const ProtectedRegion& r) { return r.file == found; }))
        for (auto& r : stripped.protectedRegions) {
            r.file = found;
            if (!r.closed) ctx.error(PreprocessorError::Kind::Other, unclosedProtectedMessage(),
                                     found, r.line, 0, 0);
            ctx.protectedRegions.push_back(r);
        }

    // Logged here -- at the moment the include is actually resolved and
    // opened, before recursing into its own content -- rather than by the
    // caller after this whole top-level `process()` call returns, so a
    // caller watching this stream sees each file as it's discovered instead
    // of all-at-once at the very end (see this method's own doc comment in
    // sv_preprocessor.h).
    if (ctx.progressLog) {
        *ctx.progressLog << "[parsed]   included: " << found << "\n";
        ctx.progressLog->flush();
    }

    // Once per file: a file read again (an include guard's second visit)
    // was read from the same disk state as far as the result goes.
    if (std::none_of(ctx.includeSites.begin(), ctx.includeSites.end(),
                     [&](const IncludeSite& s) { return s.file == found; }))
        ctx.includeSites.push_back({found, includer, line, contentHash(ss.str()),
                                    stat ? stat->size : -1, stat ? stat->mtimeNs : 0, statNs,
                                    column, endColumn});
    ctx.includeStack.push_back(found);
    processSource(stripped.source, found, ctx, depth + 1);
    ctx.includeStack.pop_back();
}

// ---------------------------------------------------------------------------
// Line-level processing
// ---------------------------------------------------------------------------

static void processSource(const std::string& source, const std::string& filepath,
                           Ctx& ctx, int depth) {
    std::istringstream iss(source);
    std::string line;
    int lineNo = 0;
    std::vector<std::string> rawLines; // `source` split into lines, on the first `define

    // Emit one output line (content + newline) and record its origin in the source map.
    // depth == 0 means we are in the primary compiled file; use "" so callers can
    // distinguish primary-file lines from included-file lines with a simple empty check.
    const std::string mapFile = depth > 0 ? filepath : std::string{};
    // `atLine < 0` means "use the current lineNo" (the common case); an
    // explicit value lets a multi-line-merged invocation's real content be
    // attributed to the line it *started* on, even though `lineNo` has since
    // advanced past the continuation lines consumed to complete it.
    auto emitLine = [&](const std::string& content, std::vector<ColShift> shifts = {},
                         int atLine = -1) {
        ctx.output += content;
        ctx.output += '\n';
        ctx.sourceMap.push_back({mapFile, atLine < 0 ? lineNo : atLine, std::move(shifts)});
    };
    auto emitBlank = [&](int atLine = -1) {
        ctx.output += '\n';
        ctx.sourceMap.push_back({mapFile, atLine < 0 ? lineNo : atLine});
    };

    // Appends further physical lines onto `curLine` for as long as it ends
    // mid an open function-like macro invocation, advancing `lineNo` as it
    // consumes each one. Returns the merged text plus the original line
    // number of every continuation line consumed (in order) -- the caller
    // emits the real (merged) content first, attributed to the *first*
    // line, then a blank for each continuation line, preserving the
    // one-output-line-per-physical-input-line invariant the rest of the
    // pipeline (translateLine, ANTLR line numbers) depends on. Note this
    // means any token that lands specifically on a continuation line still
    // gets attributed to the first line for diagnostics/hover purposes --
    // an accepted imprecision, matching how multi-line `define bodies
    // already attribute their whole body to the starting line.
    //
    // Each line's `//` comment ends at that line (plan.md §6.39 P2): when a
    // call continues, the first line's and every continuation line's comment
    // are dropped, and the lines are joined with a space, so that a comment
    // can't swallow the rest of the call and two lines' tokens don't glue.
    auto mergeInvocationContinuation =
        [&](std::string curLine) -> std::pair<std::string, std::vector<int>> {
        std::vector<int> continuationLines;
        std::string merged{codeOf(curLine)};
        if (!hasUnterminatedInvocation(merged, ctx.macros)) return {curLine, continuationLines};
        do {
            std::string contLine;
            if (!std::getline(iss, contLine)) break;
            ++lineNo;
            if (!contLine.empty() && contLine.back() == '\r') contLine.pop_back();
            merged += ' ';
            merged += codeOf(contLine);
            continuationLines.push_back(lineNo);
        } while (hasUnterminatedInvocation(merged, ctx.macros));
        return {merged, continuationLines};
    };

    // Whether the previous line ended inside a `/* */` comment (plan.md
    // §6.39 P1). Comment text is copied through as it is: no macro in it is
    // expanded, and a directive in it is text. Tracked in inactive regions
    // too, since a directive inside a comment can't end one.
    bool inBlockComment = false;

    while (std::getline(iss, line)) {
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();

        // A line that starts inside a block comment: the comment's text, up
        // to its `*/`, is `commentPrefix`; the rest of the line is code (and
        // never a directive).
        std::string commentPrefix;
        if (inBlockComment) {
            const size_t end = blockCommentEnd(line);
            if (end == std::string::npos) {
                if (ctx.isOutputting()) emitLine(line);
                else emitBlank();
                continue;
            }
            commentPrefix = line.substr(0, end);
            line.erase(0, end);
            inBlockComment = false;
        }

        // Locate first non-whitespace character
        size_t ws = line.find_first_not_of(" \t");
        bool startsWithBacktick =
            commentPrefix.empty() && ws != std::string::npos && line[ws] == '`';

        if (!startsWithBacktick) {
            // Regular source line: expand macros if outputting. Only the code
            // portion before a trailing `//` comment is scanned for macro
            // invocations -- backtick-looking text inside a comment (common
            // in doc comments showing example macro usage) must not be
            // treated as a real invocation. expandStr copies `/* */`
            // comments on the line through too.
            if (ctx.isOutputting()) {
                int firstLineNo = lineNo;
                auto [merged, contLines] = mergeInvocationContinuation(line);
                lineCommentPos(merged, &inBlockComment);
                auto [code, comment] = splitLineComment(merged);
                std::vector<ColShift> shifts;
                std::string expanded =
                    expandStr(std::string(code), ctx.macros, ctx.pending, 0, &shifts);
                for (auto& sh : shifts) sh.outputCol += static_cast<int>(commentPrefix.size());
                ctx.pendingAt(mapFile, firstLineNo, commentPrefix + line);
                emitLine(commentPrefix + expanded + std::string(comment), std::move(shifts),
                         firstLineNo);
                for (int ln : contLines) emitBlank(ln);
            } else {
                lineCommentPos(line, &inBlockComment);
                emitBlank();
            }
            continue;
        }
        // A directive's line may open a block comment too.
        lineCommentPos(line, &inBlockComment);

        // Parse directive name
        size_t i = ws + 1;
        std::string dir = readIdent(line, i);
        std::string_view rest(line.data() + i, line.size() - i);
        // The directive's extent: from the backtick to the end of its code.
        const int dirColumn = static_cast<int>(ws);
        const int dirEnd = [&] {
            const std::string_view code = codeOf(line);
            const size_t last = code.find_last_not_of(" \t\r");
            return last == std::string_view::npos ? dirColumn : static_cast<int>(last + 1);
        }();
        auto directiveError = [&](std::string message) {
            ctx.error(PreprocessorError::Kind::Other, std::move(message), mapFile, lineNo,
                      dirColumn, dirEnd);
        };

        // ---- Conditional directives (processed even when skipping) ----

        if (dir == "ifdef" || dir == "ifndef") {
            std::string macName = std::string(trimSV(stripLineComment(rest)));
            bool defined = ctx.macros.count(macName) > 0;
            bool active  = (dir == "ifdef") ? defined : !defined;
            ctx.condStack.push_back({active, active, false, mapFile, lineNo, dirColumn, dirEnd});
            emitBlank();
            continue;
        }
        if (dir == "elsif") {
            if (ctx.condStack.empty()) {
                directiveError("`elsif without `ifdef");
            } else {
                auto& top = ctx.condStack.back();
                if (top.inElse) {
                    directiveError("`elsif after `else");
                } else {
                    std::string macName = std::string(trimSV(stripLineComment(rest)));
                    bool defined = ctx.macros.count(macName) > 0;
                    bool cond = !top.seenTrue && defined;
                    top.active = cond;
                    if (cond) top.seenTrue = true;
                }
            }
            emitBlank();
            continue;
        }
        if (dir == "else") {
            if (ctx.condStack.empty()) {
                directiveError("`else without `ifdef");
            } else {
                auto& top = ctx.condStack.back();
                if (top.inElse) { directiveError("duplicate `else"); }
                else { top.inElse = true; top.active = !top.seenTrue; }
            }
            emitBlank();
            continue;
        }
        if (dir == "endif") {
            if (ctx.condStack.empty()) directiveError("`endif without `ifdef");
            else ctx.condStack.pop_back();
            emitBlank();
            continue;
        }

        // ---- Non-conditional directives (skip when not outputting) ----

        if (!ctx.isOutputting()) { emitBlank(); continue; }

        if (dir == "define") {
            // A `define body may span multiple physical lines via backslash-
            // continuation (same rule as the C preprocessor): a trailing '\'
            // deletes the following newline, splicing the next physical line
            // directly onto the end of this one (no separator inserted). Each
            // consumed physical line still needs its own source-map entry, so
            // the define line's blank is emitted first, then one more per
            // continuation line consumed, before parsing the merged body.
            //
            // A `//` comment on a continued line ends at that line (IEEE
            // 1800-2017 22.5.1; plan.md §6.39 P3): it is dropped, with the
            // `\` that ends it, before the next line is spliced on. The last
            // line keeps its comment (the body is cut at it below, and a
            // one-line define's trailing comment is its doc).
            int defineLine = lineNo;
            std::string mergedRest(rest);
            emitBlank();
            while (!mergedRest.empty() && mergedRest.back() == '\\') {
                mergedRest.pop_back();
                // The segment appended last: everything after the previous
                // splice point. Its comment, if any, goes.
                if (const size_t c = lineCommentPos(mergedRest); c != std::string::npos) {
                    mergedRest.erase(c);
                    mergedRest += ' ';
                }
                std::string contLine;
                if (!std::getline(iss, contLine)) break;
                ++lineNo;
                if (!contLine.empty() && contLine.back() == '\r') contLine.pop_back();
                mergedRest += contLine;
                emitBlank();
            }
            auto opt = parseMacroDefinition(mergedRest, ctx.macros, ctx.pending);
            ctx.pendingAt(mapFile, defineLine, line);
            if (opt) {
                const int column = static_cast<int>(i + opt->nameOffset);
                if (rawLines.empty()) {
                    std::istringstream all(source);
                    for (std::string l; std::getline(all, l);) rawLines.push_back(std::move(l));
                }
                std::string doc = macroDocAbove(rawLines, defineLine);
                if (doc.empty() && lineNo == defineLine)
                    doc = cleanDocComment({std::string(splitLineComment(mergedRest).second)});
                ctx.macroRecords.push_back({opt->name, opt->body, defineLine, column, mapFile,
                                            opt->isFunctionLike, std::move(opt->params),
                                            std::move(opt->defaults), std::move(doc)});
                ctx.lastDefine[ctx.macroRecords.back().name] = ctx.macroRecords.back();
            }
        } else if (dir == "begin_keywords" || dir == "end_keywords") {
            // Kept in the output (plan.md §6.77 S4): the lexer puts the line
            // on the hidden channel and parseSource applies the version to
            // the tokens after it, which here are in output order -- across
            // includes, and only for an active branch.
            if (dir == "begin_keywords") {
                const std::string_view v = trimSV(stripLineComment(rest));
                if (!parseKeywordVersion(v))
                    directiveError("`begin_keywords: unknown version " + std::string(v) +
                                   " (IEEE 1800-2017 22.14 lists \"1364-1995\" to \"1800-2017\")");
                ++ctx.keywordDepth;
            } else if (ctx.keywordDepth == 0) {
                directiveError("`end_keywords without `begin_keywords");
            } else {
                --ctx.keywordDepth;
            }
            emitLine(line);
        } else if (dir == "undef") {
            ctx.macros.erase(std::string(trimSV(stripLineComment(rest))));
            emitBlank();
        } else if (dir == "undefineall") {
            ctx.macros.clear();
            emitBlank();
        } else if (dir == "include") {
            std::string_view r = trimSV(rest);
            std::string filename;
            int nameEnd = dirEnd;  // a malformed directive: up to the end of its code
            // A malformed directive's message; empty while the name is fine.
            std::string malformed = "`include: missing or malformed filename";
            int malformedColumn = dirColumn;
            // The name inside one "name" / <name> at the start of `t`, and
            // where it ends in `t`; nullopt if `t` doesn't start with one.
            auto quoted = [](std::string_view t) -> std::optional<std::pair<std::string, size_t>> {
                if (t.empty() || (t.front() != '"' && t.front() != '<')) return std::nullopt;
                const size_t end = t.find(t.front() == '"' ? '"' : '>', 1);
                if (end == std::string_view::npos || end == 1) return std::nullopt;
                return std::pair{std::string(t.substr(1, end - 1)), end + 1};
            };
            if (auto q = quoted(r)) {
                filename = q->first;
                nameEnd = static_cast<int>(r.data() - line.data() + q->second);
            } else if (!r.empty() && r.front() == '`') {
                // `include `MACRO (plan.md §6.36, IEEE 1800-2017 22.4): the
                // argument expanded with the macros defined here must be
                // exactly one quoted or angle-bracketed name.
                malformedColumn = static_cast<int>(r.data() - line.data());
                size_t k = 1;
                const std::string macro = readIdent(std::string(r), k);
                const std::string_view arg = trimSV(codeOf(r));
                if (!macro.empty() && !ctx.macros.count(macro)) {
                    malformed = "`include: macro `" + macro + " is not defined";
                    nameEnd = malformedColumn + 1 + static_cast<int>(macro.size());
                } else {
                    std::vector<std::string> expandErrors;
                    const std::string expanded =
                        expandStr(std::string(arg), ctx.macros, expandErrors, 0);
                    const std::string_view t = trimSV(expanded);
                    auto q2 = quoted(t);
                    if (q2 && trimSV(t.substr(q2->second)).empty() && expandErrors.empty()) {
                        filename = q2->first;
                    } else {
                        malformed = "`include: `" + macro + " does not expand to a file name (" +
                                    (expandErrors.empty() ? "got: " + std::string(t)
                                                          : expandErrors.front()) + ")";
                    }
                }
            }
            if (filename.empty()) {
                ctx.error(PreprocessorError::Kind::IncludeMalformed, malformed, mapFile, lineNo,
                          malformedColumn, nameEnd);
                emitBlank();
            } else {
                processInclude(filename, filepath, mapFile, lineNo, dirColumn, nameEnd, ctx,
                               depth);
                // No blank line: included content replaces the `include line.
                // The recursive processSource call pushed source map entries for it.
            }
        } else {
            // Unknown directive starting the line — try macro expansion of the whole line
            int firstLineNo = lineNo;
            auto [merged, contLines] = mergeInvocationContinuation(line);
            std::vector<ColShift> shifts;
            std::string expanded = expandStr(merged, ctx.macros, ctx.pending, 0, &shifts);
            ctx.pendingAt(mapFile, firstLineNo, line);
            emitLine(expanded, std::move(shifts), firstLineNo);
            for (int ln : contLines) emitBlank(ln);
        }
    }
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

SvPreprocessor::SvPreprocessor(std::vector<std::string> includePaths)
    : m_includePaths(std::move(includePaths)) {}

void SvPreprocessor::define(const std::string& name, const std::string& value) {
    m_predefined.emplace_back(name, value);
}

void SvPreprocessor::define(const MacroRecord& macro) {
    m_seeded.push_back(macro);
}

void SvPreprocessor::preinclude(const std::string& name) {
    m_preincludes.push_back(name);
}

PreprocessorResult SvPreprocessor::process(const std::string& source,
                                            const std::string& filepath,
                                            std::ostream* progressLog) {
    Ctx ctx{.includePaths = m_includePaths, .progressLog = progressLog};

    // Seed macro table from predefined macros
    for (const auto& [name, value] : m_predefined)
        ctx.macros.seed(name, MacroDef{.isFunctionLike = false, .body = value});
    for (const auto& m : m_seeded)
        ctx.macros.seed(m.name, MacroDef{.isFunctionLike = m.isFunctionLike, .params = m.params,
                                         .defaults = m.defaults, .body = m.body});
    // Inherited macros (plan.md §6.43): seeded last, and tracked from here
    // on -- the pre-includes below are the compile's own.
    MacroMap::Tracking tracking;
    if (m_inherited) {
        for (const auto& m : *m_inherited)
            ctx.macros.seed(m.name, MacroDef{.isFunctionLike = m.isFunctionLike, .params = m.params,
                                             .defaults = m.defaults, .body = m.body,
                                             .file = m.file, .line = m.line});
        ctx.macros.track(&tracking);
    }

    for (const auto& name : m_preincludes) {
        if (resolveInclude(name, filepath, ctx.includePaths).empty()) {
            if (std::none_of(ctx.includeDirectives.begin(), ctx.includeDirectives.end(),
                             [&](const IncludeDirective& d) {
                                 return d.fromFile == filepath && d.name == name;
                             }))
                ctx.includeDirectives.push_back({name, filepath, ""});
            continue;
        }
        processInclude(name, filepath, "", 0, 0, 0, ctx, 0);
    }

    processSource(source, filepath, ctx, 0);

    // At the outermost block left open.
    if (!ctx.condStack.empty()) {
        const auto& open = ctx.condStack.front();
        ctx.error(PreprocessorError::Kind::Other, "unterminated `ifdef/`ifndef block",
                  open.file, open.line, open.column, open.endColumn);
    }

    PreprocessorResult result{std::move(ctx.output), std::move(ctx.errors),
                              std::move(ctx.macroRecords), std::move(ctx.sourceMap),
                              std::move(ctx.includeSites), std::move(ctx.includeDirectives),
                              std::move(ctx.protectedRegions)};
    m_macroScope.reset();
    if (m_inherited) {
        ctx.macros.track(nullptr);
        MacroScopeResult scope;
        scope.inheritedReads = std::move(tracking.reads);
        // The effect: what the compile defined or undefined that is still
        // so at its end, as its last `define of each name recorded it.
        MacroEffect effect;
        effect.clearAll = tracking.cleared;
        std::set<std::string> names(tracking.touched.begin(), tracking.touched.end());
        if (tracking.cleared)
            for (const auto& [name, def] : ctx.macros.all()) names.insert(name);
        for (const auto& name : names) {
            const auto& all = ctx.macros.all();
            if (!all.count(name)) {
                if (!tracking.cleared) effect.undefs.push_back(name);
                continue;
            }
            const auto rec = ctx.lastDefine.find(name);
            if (rec != ctx.lastDefine.end()) {
                effect.defines.push_back(rec->second);
            } else {  // defined by a seed after `undefineall: can't be
                const MacroDef& def = all.at(name);
                MacroRecord r{name, def.body, 0};
                r.isFunctionLike = def.isFunctionLike;
                r.params = def.params;
                r.defaults = def.defaults;
                effect.defines.push_back(std::move(r));
            }
        }
        scope.effect = std::move(effect);
        m_macroScope = std::move(scope);
    }
    return result;
}

void SvPreprocessor::inherit(std::vector<MacroRecord> macros) {
    m_inherited = std::move(macros);
}

bool MacroEffect::operator==(const MacroEffect& o) const {
    if (clearAll != o.clearAll || undefs != o.undefs || defines.size() != o.defines.size())
        return false;
    for (size_t i = 0; i < defines.size(); ++i) {
        const auto& a = defines[i];
        const auto& b = o.defines[i];
        if (a.name != b.name || a.file != b.file || a.line != b.line || a.column != b.column ||
            macroFingerprint(a) != macroFingerprint(b))
            return false;
    }
    return true;
}

std::string macroFingerprint(const MacroRecord& m) {
    std::string key = m.isFunctionLike ? "f" : "o";
    for (size_t i = 0; i < m.params.size(); ++i) {
        key += '\x1f' + m.params[i];
        key += i < m.defaults.size() && m.defaults[i] ? "=" + *m.defaults[i] : std::string("\x1e");
    }
    key += '\x1d' + m.body;
    return contentHash(key).substr(0, 16);
}

} // namespace svfront
