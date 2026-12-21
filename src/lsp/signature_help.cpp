#include "signature_help.h"
#include "lsp/symbol_utils.h"
#include "compiler/parse_record.h"
#include "lsp/macro_resolution.h"
#include "lsp/symbol_resolution.h"
#include "lsp/sv_keyword_signatures.h"
#include "lsp/sv_system_tasks.h"
#include <algorithm>
#include <cctype>
#include <optional>
#include <regex>
#include <tuple>

namespace {

bool isIdentChar(unsigned char c)
{
    return std::isalnum(c) || c == '_' || c == '$';
}

// Converts a 0-based (line, character) LSP position to a flat byte offset
// into `text`. Returns std::nullopt if `line` is beyond the text.
std::optional<size_t> toOffset(const std::string& text, unsigned line, unsigned character)
{
    size_t offset = 0;
    unsigned curLine = 0;
    while (curLine < line) {
        size_t nl = text.find('\n', offset);
        if (nl == std::string::npos) return std::nullopt;
        offset = nl + 1;
        ++curLine;
    }
    offset += character;
    return offset <= text.size() ? std::optional<size_t>(offset) : std::nullopt;
}

struct InstantiationHeader {
    std::string typeName;
    std::string instanceName;
};

// Reads the two identifiers immediately before `parenOffset` (the `(`
// itself): `<typeName> <instanceName> (`. Fails (returns nullopt) for
// anything else, including a parameter override block (`Module #(...)
// inst (`) -- a disclosed, un-handled shape; see this file's own header.
std::optional<InstantiationHeader> parseInstantiationHeader(
    const std::string& text, size_t parenOffset)
{
    auto skipWsBack = [&](size_t& i) {
        while (i > 0 && std::isspace(static_cast<unsigned char>(text[i - 1]))) --i;
    };
    auto readIdentBack = [&](size_t& i) {
        size_t end = i;
        while (i > 0 && isIdentChar(static_cast<unsigned char>(text[i - 1]))) --i;
        return text.substr(i, end - i);
    };

    size_t i = parenOffset;
    skipWsBack(i);
    std::string instanceName = readIdentBack(i);
    if (instanceName.empty()) return std::nullopt;

    skipWsBack(i);
    std::string typeName = readIdentBack(i);
    if (typeName.empty()) return std::nullopt;

    return InstantiationHeader{std::move(typeName), std::move(instanceName)};
}

struct CallHeader {
    std::string name;
    // True for a `Class::`/`pkg::`-qualified call (plan.md §6.26); the
    // qualifier itself is resolved by resolveSymbolAt.
    bool qualified = false;
};

// Reads the single identifier immediately before `parenOffset`: a bare
// function/task call header, `<calleeName> (`, optionally preceded by a
// `Class::`/`pkg::` scope. Tried only after parseInstantiationHeader's
// two-identifier shape above fails to resolve to a known Module/Interface/
// Program -- see plan.md §6.22's follow-up section. Deliberately scoped to
// *undotted* calls only: if a '.' immediately precedes the identifier (or
// its scope prefix, skipping whitespace), this is a dotted call
// (`obj.method(`, see dottedCallName) -- nullopt.
std::optional<CallHeader> parseCallHeader(const std::string& text, size_t parenOffset)
{
    auto skipWsBack = [&](size_t& i) {
        while (i > 0 && std::isspace(static_cast<unsigned char>(text[i - 1]))) --i;
    };
    auto readIdentBack = [&](size_t& i) {
        size_t end = i;
        while (i > 0 && isIdentChar(static_cast<unsigned char>(text[i - 1]))) --i;
        return text.substr(i, end - i);
    };

    size_t i = parenOffset;
    skipWsBack(i);
    std::string name = readIdentBack(i);
    if (name.empty()) return std::nullopt;

    // A "::" immediately before the name means a scope-qualified call --
    // walk back over one or more "Scope::" segments.
    bool qualified = false;
    while (i >= 2 && text[i - 1] == ':' && text[i - 2] == ':') {
        i -= 2;
        skipWsBack(i);
        if (i > 0 && text[i - 1] == ')') { // `C #(X)::f(` (plan.md §6.45 S2)
            int depth = 0;
            size_t k = i;
            while (k > 0) {
                const char c = text[--k];
                if (c == ')') ++depth;
                else if (c == '(' && --depth == 0) break;
            }
            if (depth != 0) return std::nullopt;
            i = k;
            skipWsBack(i);
            if (i == 0 || text[i - 1] != '#') return std::nullopt;
            --i;
            skipWsBack(i);
        }
        if (readIdentBack(i).empty()) return std::nullopt;
        qualified = true;
        skipWsBack(i);
    }

    skipWsBack(i);
    if (i > 0 && text[i - 1] == '.') return std::nullopt; // dotted -- see dottedCallName

    return CallHeader{std::move(name), qualified};
}

// What a call's parentheses can take arguments of: a function or task, and
// a sequence, property or let with its formals (plan.md §6.49 S4).
bool hasSignature(const SymbolRow& row)
{
    return row.kind == "Function" || row.kind == "Task" || row.kind == "Sequence" ||
           row.kind == "Property" || row.kind == "Let";
}

// The call name ending at `nameEnd` resolved as hover/definition resolve it
// (resolveSymbolAt: `::` qualifiers, `.` receiver chains, bare names
// innermost-scope-first through imports), kept only if that is exact and a
// Function/Task. A qualifier or receiver that is understood but has no such
// method, or isn't understood at all, gives nullopt (plan.md §6.26's
// fail-closed rule).
std::optional<ResolvedSymbol> resolveCallName(SymbolDatabase& db, const std::string& curPath,
                                              const std::string& text, size_t nameEnd,
                                              const std::string& name)
{
    const lsp::Position pos = positionForOffset(text, nameEnd - name.size());
    auto r = resolveSymbolAt(db, curPath, text, pos.line, pos.character);
    if (!r || !r->exact || !hasSignature(r->row)) return std::nullopt;
    return r;
}

// The name of a dotted call (`obj.method(`, `obj.field.method(`) ending at
// `nameEnd` -- tried only after parseCallHeader fails, i.e. only when a '.'
// (not '::') precedes it (plan.md §6.27). dotCompletionContext at the name's
// own end returns the call name as `prefix`.
std::optional<std::string> dottedCallName(const std::string& text, size_t nameEnd)
{
    const lsp::Position pos = positionForOffset(text, nameEnd);
    auto dot = dotCompletionContext(text, pos.line, pos.character);
    if (!dot || dot->prefix.empty()) return std::nullopt;
    return dot->prefix;
}

struct ActiveParam {
    int                        index;
    std::optional<std::string> namedPort;
};

// Scans forward from just inside `parenOffset` to `cursorOffset`, counting
// top-level (paren/bracket/brace-depth-0) commas to get a positional index,
// and separately checking whether the argument the cursor is currently in
// starts with a named port connection (`.portName(` -- ubiquitous in real
// SV verification code) so that can be resolved by name instead of
// position. No string-literal awareness (same disclosed simplification as
// findEnclosingParen, lsp/symbol_utils.h).
ActiveParam computeActiveParam(const std::string& text, size_t parenOffset, size_t cursorOffset)
{
    int index = 0;
    int depth = 0;
    size_t segStart = parenOffset + 1;
    for (size_t i = parenOffset + 1; i < cursorOffset && i < text.size(); ++i) {
        char c = text[i];
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') --depth;
        else if (c == ',' && depth == 0) { ++index; segStart = i + 1; }
    }

    size_t j = segStart;
    while (j < text.size() && std::isspace(static_cast<unsigned char>(text[j]))) ++j;
    if (j < text.size() && text[j] == '.') {
        ++j;
        size_t idStart = j;
        while (j < text.size() && isIdentChar(static_cast<unsigned char>(text[j]))) ++j;
        if (j > idStart) return {index, text.substr(idStart, j - idStart)};
    }
    return {index, std::nullopt};
}

// A system task/function call (`$display(`, plan.md §6.29 part C), from the
// static table in sv_system_tasks.h. activeParameter clamps to a variadic
// tail (`args...`) once past the fixed parameters. `$fatal([finish_number],
// format, ...)`'s leading optional parameter is taken as omitted when the
// first argument is a string literal, so the format string is highlighted.
lsp::SignatureHelp systemTaskHelp(const SystemTask& task, const std::string& text,
                                  size_t parenOffset, size_t cursorOffset)
{
    const std::vector<std::string> params = systemTaskParams(task);
    int index = computeActiveParam(text, parenOffset, cursorOffset).index;

    if (params.size() > 1 && params[0].front() == '[' && params[1] == "format") {
        size_t j = parenOffset + 1;
        while (j < text.size() && std::isspace(static_cast<unsigned char>(text[j]))) ++j;
        if (j < text.size() && text[j] == '"') ++index;
    }
    const auto isVariadic = [](const std::string& p) {
        return p.ends_with("...") || p.ends_with("...]");
    };
    if (!params.empty() && index >= static_cast<int>(params.size()) && isVariadic(params.back()))
        index = static_cast<int>(params.size()) - 1;

    lsp::SignatureInformation sig;
    std::string label = std::string(task.name) + "(";
    lsp::Array<lsp::ParameterInformation> params_;
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i > 0) label += ", ";
        label += params[i];
        lsp::ParameterInformation p;
        p.label = params[i];
        params_.push_back(std::move(p));
    }
    label += ")";

    sig.label         = std::move(label);
    sig.documentation = std::string(task.doc);
    sig.parameters    = std::move(params_);
    if (index >= 0 && static_cast<std::size_t>(index) < params.size())
        sig.activeParameter = static_cast<unsigned>(index);

    lsp::SignatureHelp help;
    help.signatures.push_back(std::move(sig));
    help.activeSignature = 0u;
    return help;
}

// A built-in type's method call (`q.push_back(`, `s.substr(`, plan.md
// §6.76 S3), from sv_builtin_methods.h.
lsp::SignatureHelp builtinMemberHelp(const BuiltinMemberAt& m, const std::string& text,
                                     size_t parenOffset, size_t cursorOffset)
{
    const std::vector<std::string> params = builtinMemberParams(*m.member);
    const int index = computeActiveParam(text, parenOffset, cursorOffset).index;
    lsp::SignatureInformation sig;
    std::string label = std::string(m.member->name) + "(";
    lsp::Array<lsp::ParameterInformation> infos;
    for (size_t i = 0; i < params.size(); ++i) {
        if (i > 0) label += ", ";
        label += params[i];
        lsp::ParameterInformation p;
        p.label = params[i];
        infos.push_back(std::move(p));
    }
    sig.label         = label + ")";
    sig.documentation = "built in, of " + m.typeName;
    sig.parameters    = std::move(infos);
    if (index >= 0 && static_cast<size_t>(index) < params.size())
        sig.activeParameter = static_cast<unsigned>(index);
    lsp::SignatureHelp help;
    help.signatures.push_back(std::move(sig));
    help.activeSignature = 0u;
    return help;
}

// A keyword construct's header (`for (`, `assert property (`, plan.md §6.29
// part B): the identifier directly before `(` is a KEYWORD_SIGNATURES
// keyword, and for an entry with a prefix, the identifier before it is that
// prefix. An entry with a matching prefix wins over one without. (A
// backtick call, `` `assert( ``, never gets here: macros are checked first.)
const KeywordSignature* findKeywordHeader(const std::string& text, size_t parenOffset)
{
    auto skipWsBack = [&](size_t& i) {
        while (i > 0 && std::isspace(static_cast<unsigned char>(text[i - 1]))) --i;
    };
    auto readIdentBack = [&](size_t& i) {
        size_t end = i;
        while (i > 0 && isIdentChar(static_cast<unsigned char>(text[i - 1]))) --i;
        return text.substr(i, end - i);
    };

    size_t i = parenOffset;
    skipWsBack(i);
    const std::string keyword = readIdentBack(i);
    if (keyword.empty()) return nullptr;
    skipWsBack(i);
    const std::string before = readIdentBack(i);

    const KeywordSignature* unprefixed = nullptr;
    for (const auto& k : KEYWORD_SIGNATURES) {
        if (k.keyword != keyword) continue;
        if (k.prefix.empty()) unprefixed = &k;
        else if (k.prefix == before) return &k;
    }
    return unprefixed;
}

lsp::SignatureHelp keywordHelp(const KeywordSignature& kw, const std::string& text,
                               size_t parenOffset, size_t cursorOffset)
{
    std::vector<std::string> params;
    for (size_t start = 0;;) {
        size_t sep = kw.params.find("; ", start);
        params.emplace_back(kw.params.substr(
            start, sep == std::string_view::npos ? std::string_view::npos : sep - start));
        if (sep == std::string_view::npos) break;
        start = sep + 2;
    }

    // Top-level `;` count (for) or whether a top-level `[` was typed (foreach).
    int index = 0;
    int depth = 0;
    for (size_t i = parenOffset + 1; i < cursorOffset && i < text.size(); ++i) {
        const char c = text[i];
        if (c == '[' && depth == 0 && kw.separator == KeywordSeparator::Bracket) index = 1;
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') --depth;
        else if (c == ';' && depth == 0 && kw.separator == KeywordSeparator::Semicolon) ++index;
    }

    std::string head = kw.prefix.empty() ? std::string(kw.keyword)
                                         : std::string(kw.prefix) + " " + std::string(kw.keyword);
    std::string label;
    switch (kw.separator) {
    case KeywordSeparator::Bracket:
        label = head + " (" + params[0] + "[" + params[1] + "])";
        break;
    case KeywordSeparator::Comma:
        label = head + "(" + params[0] + ")";
        break;
    default:
        label = head + " (";
        for (size_t i = 0; i < params.size(); ++i) label += (i ? "; " : "") + params[i];
        label += ")";
    }

    lsp::SignatureInformation sig;
    lsp::Array<lsp::ParameterInformation> params_;
    for (auto& p : params) {
        lsp::ParameterInformation pi;
        pi.label = p;
        params_.push_back(std::move(pi));
    }
    sig.label         = std::move(label);
    sig.documentation = std::string(kw.doc);
    sig.parameters    = std::move(params_);
    if (index < static_cast<int>(params.size())) sig.activeParameter = static_cast<unsigned>(index);

    lsp::SignatureHelp help;
    help.signatures.push_back(std::move(sig));
    help.activeSignature = 0u;
    return help;
}

// A macro invocation's name (plan.md §6.29 part A): the identifier directly
// before `(`, itself directly preceded by a backtick. Empty if it isn't one.
std::string macroCallName(const std::string& text, size_t parenOffset)
{
    size_t i = parenOffset;
    while (i > 0 && std::isspace(static_cast<unsigned char>(text[i - 1]))) --i;
    const size_t end = i;
    while (i > 0 && isIdentChar(static_cast<unsigned char>(text[i - 1]))) --i;
    if (i == end || i == 0 || text[i - 1] != '`') return {};
    return text.substr(i, end - i);
}

lsp::SignatureHelp macroHelp(const MacroRow& macro, const std::string& text,
                             size_t parenOffset, size_t cursorOffset)
{
    const int index = computeActiveParam(text, parenOffset, cursorOffset).index;

    lsp::SignatureInformation sig;
    lsp::Array<lsp::ParameterInformation> params_;
    for (std::size_t i = 0; i < macro.params.size(); ++i) {
        std::string plabel = macro.params[i];
        if (i < macro.defaults.size() && macro.defaults[i]) plabel += " = " + *macro.defaults[i];
        lsp::ParameterInformation p;
        p.label = plabel;
        params_.push_back(std::move(p));
    }

    sig.label      = macroSignature(macro);
    sig.parameters = std::move(params_);
    if (!macro.doc.empty()) sig.documentation = macro.doc;
    if (index >= 0 && static_cast<std::size_t>(index) < macro.params.size())
        sig.activeParameter = static_cast<unsigned>(index);

    lsp::SignatureHelp help;
    help.signatures.push_back(std::move(sig));
    help.activeSignature = 0u;
    return help;
}

} // namespace

lsp::TextDocument_SignatureHelpResult SignatureHelpProvider::getSignatureHelp(
    const lsp::SignatureHelpParams& params, SymbolDatabase& db,
    const std::string& docText)
{
    auto cursorOffset = toOffset(docText, params.position.line, params.position.character);
    if (!cursorOffset) return nullptr;

    auto parenOffset = findEnclosingParen(docText, *cursorOffset);
    if (!parenOffset) return nullptr;

    const std::string curPath{params.textDocument.uri.path()};
    const int line1 = static_cast<int>(params.position.line) + 1;

    // A macro invocation -- checked first, and never falls through: a
    // backtick call is never a function, task or keyword. An unknown or
    // object-like macro gets nothing.
    const std::string macroName = macroCallName(docText, *parenOffset);
    if (!macroName.empty()) {
        auto macro = pickMacro(db, macroName, curPath, line1);
        if (!macro || !macro->isFunctionLike) return nullptr;
        return macroHelp(*macro, docText, *parenOffset, *cursorOffset);
    }

    // A keyword construct's header -- a keyword is never a user-declared
    // name.
    if (const KeywordSignature* kw = findKeywordHeader(docText, *parenOffset))
        return keywordHelp(*kw, docText, *parenOffset, *cursorOffset);

    // Try the module/interface/program instantiation shape first
    // (`<TypeName> <InstanceName> (`); only if that fails to resolve to a
    // known design-unit type, try the bare function/task call shape
    // (`<calleeName> (`, plan.md §6.22 follow-up) instead.
    std::string calleeName;
    std::vector<SymbolRow> typeRows;
    std::optional<ResolvedSymbol> resolvedCallee; // with its bindings (§6.45 S3)
    std::string systemTaskName; // an unqualified `$name(` call
    // `new(` -- a constructor, found by context (the assigned variable's
    // class, `super.`, `C::`) by the resolver; never by name alone.
    size_t nameEnd = *parenOffset;
    while (nameEnd > 0 && std::isspace(static_cast<unsigned char>(docText[nameEnd - 1]))) --nameEnd;
    if (nameEnd >= 3 && docText.compare(nameEnd - 3, 3, "new") == 0 &&
        (nameEnd == 3 || !isIdentChar(static_cast<unsigned char>(docText[nameEnd - 4])))) {
        const lsp::Position pos = positionForOffset(docText, nameEnd - 3);
        auto ctor = resolveSymbolAt(db, curPath, docText, pos.line, pos.character);
        if (!ctor || ctor->row.name != "new") return nullptr;
        calleeName     = "new";
        resolvedCallee = ctor;
    } else if (auto header = parseInstantiationHeader(docText, *parenOffset)) {
        for (auto& row : db.findSymbolsByName(header->typeName))
            if (row.kind == "Module" || row.kind == "Interface" || row.kind == "Program")
                typeRows.push_back(row);
        calleeName = header->typeName;
    }
    if (typeRows.empty() && !resolvedCallee) {
        if (auto callee = parseCallHeader(docText, *parenOffset)) {
            calleeName = callee->name;
            if (!callee->qualified && calleeName.front() == '$') {
                systemTaskName = calleeName;
            } else {
                resolvedCallee = resolveCallName(db, curPath, docText, nameEnd, calleeName);
            }
            // Only an unqualified call that nothing visible declares falls
            // back to a name-only search; a `Class::`/`pkg::`-qualified one
            // fails closed (plan.md §6.26) -- that fallback is what made
            // `type_id::get()`-style calls resolve against an unrelated
            // same-named method elsewhere.
            if (!resolvedCallee && !callee->qualified)
                if (auto guess = guessCallee(db, curPath, callee->name)) typeRows.push_back(*guess);
        } else if (auto dotted = dottedCallName(docText, nameEnd)) {
            calleeName     = *dotted;
            resolvedCallee = resolveCallName(db, curPath, docText, nameEnd, calleeName);
            if (!resolvedCallee) {
                const lsp::Position pos = positionForOffset(docText, nameEnd - calleeName.size());
                if (auto m = builtinMemberAt(db, curPath, docText, pos.line, pos.character))
                    return builtinMemberHelp(*m, docText, *parenOffset, *cursorOffset);
            }
        }
    }
    if (!resolvedCallee && typeRows.empty()) {
        // Built-in system task/function -- only after the DB lookup fails.
        if (const SystemTask* task = findSystemTask(systemTaskName))
            return systemTaskHelp(*task, docText, *parenOffset, *cursorOffset);
        return nullptr; // fail closed
    }

    const SymbolRow best =
        resolvedCallee ? resolvedCallee->row : *pickBestSymbol(typeRows, curPath);
    const TypeBindings noBindings;
    const TypeBindings& bindings = resolvedCallee ? resolvedCallee->bindings : noBindings;
    std::vector<std::pair<std::string, std::string>> used;
    const std::string scope =
        best.scope.empty() ? best.name : best.scope + "::" + best.name;

    const std::vector<SymbolRow> ports = db.portsOf(scope);

    const auto active = computeActiveParam(docText, *parenOffset, *cursorOffset);

    lsp::SignatureInformation sig;
    std::string label = calleeName + "(";
    lsp::Array<lsp::ParameterInformation> params_;
    int activeIndex = active.index;
    if (active.namedPort) {
        auto it = std::find_if(ports.begin(), ports.end(),
            [&](const SymbolRow& p) { return p.name == *active.namedPort; });
        if (it != ports.end())
            activeIndex = static_cast<int>(it - ports.begin());
    }
    for (std::size_t i = 0; i < ports.size(); ++i) {
        if (i > 0) label += ", ";
        const std::string plabel = substituteFormals(portLabel(ports[i]), bindings, &used);
        label += plabel;
        lsp::ParameterInformation p;
        p.label = plabel;
        if (std::string doc = db.docFor(ports[i]); !doc.empty()) p.documentation = std::move(doc);
        params_.push_back(std::move(p));
    }
    label += ")";

    sig.label      = std::move(label);
    sig.parameters = std::move(params_);
    // A bound return type and the bindings used (plan.md §6.45 S3).
    std::string doc = symbolDoc(db, best);
    if (best.kind == "Function" && best.name != "new") {
        std::vector<std::pair<std::string, std::string>> retUsed;
        const std::string ret = substituteFormals(displayDetail(best), bindings, &retUsed);
        for (auto& u : retUsed)
            if (std::none_of(used.begin(), used.end(), [&](auto& x) { return x.first == u.first; }))
                used.push_back(u);
        if (!retUsed.empty()) doc = "→ `" + ret + "`" + (doc.empty() ? "" : "\n\n" + doc);
    }
    if (!used.empty()) doc += (doc.empty() ? "" : "\n\n") + bindingsNote(used);
    if (!doc.empty()) sig.documentation = std::move(doc);
    if (!ports.empty() && activeIndex >= 0 &&
        static_cast<std::size_t>(activeIndex) < ports.size()) {
        sig.activeParameter = static_cast<unsigned>(activeIndex);
    }

    lsp::SignatureHelp help;
    help.signatures.push_back(std::move(sig));
    help.activeSignature = 0u;
    return help;
}

std::optional<SignatureHelpProvider::Formals> SignatureHelpProvider::formalsAtParen(
    SymbolDatabase& db, const std::string& path, const std::string& text, size_t parenOffset,
    bool resolveCalls)
{
    auto skipWsBack = [&](size_t& i) {
        while (i > 0 && std::isspace(static_cast<unsigned char>(text[i - 1]))) --i;
    };
    auto readIdentBack = [&](size_t& i) {
        size_t end = i;
        while (i > 0 && isIdentChar(static_cast<unsigned char>(text[i - 1]))) --i;
        return text.substr(i, end - i);
    };
    auto designUnit = [&](const std::string& name) -> std::optional<SymbolRow> {
        std::vector<SymbolRow> rows;
        for (auto& r : db.findSymbolsByName(name))
            if (r.scope.empty() &&
                (r.kind == "Module" || r.kind == "Interface" || r.kind == "Program"))
                rows.push_back(r);
        if (rows.empty()) return std::nullopt;
        return *pickBestSymbol(rows, path);
    };
    auto names = [](const std::vector<SymbolRow>& rows) {
        std::vector<std::string> out;
        for (const auto& r : rows) out.push_back(r.name);
        return out;
    };

    const std::string macroName = macroCallName(text, parenOffset);
    if (!macroName.empty()) {
        const int line1 = static_cast<int>(std::count(text.begin(), text.begin() + parenOffset, '\n')) + 1;
        auto macro = pickMacro(db, macroName, path, line1);
        if (!macro || !macro->isFunctionLike) return std::nullopt;
        return Formals{macro->params, true};
    }
    if (findKeywordHeader(text, parenOffset)) return std::nullopt;

    size_t i = parenOffset;
    skipWsBack(i);
    // `Type #(`: the type's parameters, those of its header -- declared
    // before its first port.
    if (i > 0 && text[i - 1] == '#') {
        --i;
        skipWsBack(i);
        const std::string type = readIdentBack(i);
        skipWsBack(i);
        size_t kw = i;
        const std::string before = readIdentBack(kw);
        if (before == "module" || before == "interface" || before == "program" ||
            before == "macromodule")
            return std::nullopt; // its own header
        const auto unit = designUnit(type);
        if (!unit) return std::nullopt;
        const std::string scope = unit->name;
        const auto ports = db.portsOf(scope);
        std::vector<SymbolRow> params;
        for (auto& r : db.findSymbolsInScope(scope))
            if (r.kind == "Parameter" && r.filePath == unit->filePath &&
                (ports.empty() || r.line < ports.front().line ||
                 (r.line == ports.front().line && r.col < ports.front().col)))
                params.push_back(r);
        std::sort(params.begin(), params.end(), [](const SymbolRow& a, const SymbolRow& b) {
            return std::tie(a.line, a.col) < std::tie(b.line, b.col);
        });
        return Formals{names(params), false};
    }

    const size_t nameEnd = i;
    const std::string last = readIdentBack(i);
    if (last.empty()) return std::nullopt;
    // `Type inst (` or `Type #(...) inst (`.
    {
        size_t k = i;
        skipWsBack(k);
        if (k > 0 && text[k - 1] == ')') {
            int depth = 0;
            size_t m = k;
            while (m > 0) {
                const char c = text[--m];
                if (c == ')') ++depth;
                else if (c == '(' && --depth == 0) break;
            }
            k = m;
            skipWsBack(k);
            if (k > 0 && text[k - 1] == '#') {
                --k;
                skipWsBack(k);
            } else {
                k = 0; // a call's argument list, not a parameter override
            }
        }
        if (k > 0) {
            const std::string type = readIdentBack(k);
            if (!type.empty())
                if (auto unit = designUnit(type)) return Formals{names(db.portsOf(unit->name)), false};
        }
    }
    if (last[0] == '$') return std::nullopt;
    // A function or task header (`function int C::f(`): its own formals.
    // Back to the statement's start, nothing but `function`/`task` words,
    // a type and `::` (a call has `=`, `(` or a statement keyword).
    {
        size_t k = i;
        while (k > 0) {
            const char c = text[k - 1];
            if (std::isspace(static_cast<unsigned char>(c)) || isIdentChar(static_cast<unsigned char>(c)) ||
                c == ':' || c == '[' || c == ']')
                --k;
            else
                break;
        }
        const std::string head = text.substr(k, i - k);
        static const std::regex kHeader{"(^|[^A-Za-z0-9_$])(function|task)\\s"};
        if (std::regex_search(head, kHeader)) return std::nullopt;
    }
    const lsp::Position pos = positionForOffset(text, nameEnd - last.size());
    size_t before = i;
    skipWsBack(before);
    const bool bare = before == 0 || (text[before - 1] != '.' && text[before - 1] != ':');
    Formals call{{}, false, pos, bare};
    if (!resolveCalls) return call;
    auto names_ = formalsOfCall(db, path, text, call,
                                resolveSymbolAt(db, path, text, pos.line, pos.character));
    if (!names_) return std::nullopt;
    return Formals{std::move(*names_), false};
}

std::optional<SymbolRow> SignatureHelpProvider::guessCallee(SymbolDatabase& db,
                                                            const std::string& path,
                                                            const std::string& name)
{
    std::vector<SymbolRow> rows;
    for (auto& row : db.findSymbolsByName(name))
        if (hasSignature(row)) rows.push_back(row);
    if (rows.empty()) return std::nullopt;
    return *pickBestSymbol(rows, path);
}

std::optional<std::vector<std::string>> SignatureHelpProvider::formalsOfCall(
    SymbolDatabase& db, const std::string& path, const std::string& text, const Formals& f,
    const std::optional<ResolvedSymbol>& callee)
{
    if (auto exact = formalsOfCallee(db, callee)) return exact;
    if (!f.callName) return std::nullopt;
    if (f.bareCall) {
        size_t start = 0;
        for (unsigned l = 0; l < f.callName->line && start != std::string::npos; ++l) {
            start = text.find('\n', start);
            if (start != std::string::npos) ++start;
        }
        if (start == std::string::npos) return std::nullopt;
        size_t b = start + f.callName->character, e = b;
        while (e < text.size() && isIdentChar(static_cast<unsigned char>(text[e]))) ++e;
        const auto guess = guessCallee(db, path, text.substr(b, e - b));
        if (!guess) return std::nullopt;
        return formalsOfCallee(db, ResolvedSymbol{*guess, true});
    }
    if (auto m = builtinMemberAt(db, path, text, f.callName->line, f.callName->character))
        return builtinMemberParams(*m->member);
    return std::nullopt;
}

std::optional<std::vector<std::string>> SignatureHelpProvider::formalsOfCallee(
    SymbolDatabase& db, const std::optional<ResolvedSymbol>& r)
{
    if (!r || !r->exact || !hasSignature(r->row)) return std::nullopt;
    const std::string scope = r->row.scope.empty() ? r->row.name : r->row.scope + "::" + r->row.name;
    std::vector<std::string> out;
    for (const auto& port : db.portsOf(scope)) out.push_back(port.name);
    return out;
}
