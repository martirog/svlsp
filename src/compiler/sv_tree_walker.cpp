#include "compiler/sv_tree_walker.h"
#include "compiler/doc_comment.h"
#include "compiler/sv_coverage_options.h"
#include "SvBaseListener.h"
#include "SvLexer.h"
#include "SvParser.h"
#include <antlr4-runtime.h>
#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <tuple>

// ---------------------------------------------------------------------------
// Source map translation helper
// ---------------------------------------------------------------------------

// Translates a 1-based compiled line number through the source map.
// Returns the original {file, line}; file is empty when the position belongs
// to the primary compiled file (same-file, no attribution change needed).
static std::pair<std::string, int> translateLine(int compiledLine,
                                                  const std::vector<SourceLine>& map)
{
    int idx = compiledLine - 1;
    if (idx >= 0 && idx < static_cast<int>(map.size()))
        return {map[idx].file, map[idx].line};
    return {"", compiledLine};
}

// Translates a 0-based column on `compiledLine` (1-based) through that line's
// colShifts, undoing any column drift introduced by mid-line macro expansion
// earlier on the same line. Columns before the first breakpoint, or lines
// with no breakpoints at all, pass through unchanged.
static int translateColumn(int compiledLine, int compiledCol,
                            const std::vector<SourceLine>& map)
{
    int idx = compiledLine - 1;
    if (idx < 0 || idx >= static_cast<int>(map.size())) return compiledCol;
    int delta = 0;
    for (const auto& shift : map[idx].colShifts) {
        if (compiledCol >= shift.outputCol) delta = shift.delta;
        else break;
    }
    return compiledCol + delta;
}

// Extracts the bare identifier for a class/interface/struct/typedef-typed
// declaration's data_type_or_implicit (e.g. "MyClass" from "MyClass foo;"),
// or "" for a built-in type (logic, int, ...) or any other data_type
// alternative with no member scope to resolve into (struct/enum literal,
// string, event, ...). Powers dot-completion's object-type resolution
// (plan.md §6.10) via Signal/Parameter ParseRecord::detail.
// Ignores any trailing packed_dimension/parameter_value_assignment: `foo` is
// what SymbolDatabase::findSymbolsInScope keys a class/interface's member
// scope by, not `foo [7:0]` or `foo#(...)`.
// "pkg" for `pkg::`, "$unit" for `$unit::`, "" when there's no package scope.
static std::string packageScopeName(SvParser::Package_scopeContext* ps)
{
    if (!ps) return "";
    if (auto* pi = ps->package_identifier())
        return pi->IDENTIFIER() ? pi->IDENTIFIER()->getText() : "";
    return "$unit";
}

// The `::`-joined name path of a class_type -- `[pkg::]C[::Nested...]` --
// with every parameter value assignment (`#(...)`) dropped: only the name
// path matters for resolving which class is meant (plan.md §6.30 step A).
// "" if the class_type has no identifier.
static std::string classTypeName(SvParser::Class_typeContext* ct)
{
    if (!ct) return "";
    auto* psci = ct->ps_class_identifier();
    if (!psci || !psci->class_identifier() || !psci->class_identifier()->IDENTIFIER())
        return "";
    std::string name;
    if (auto pkg = packageScopeName(psci->package_scope()); !pkg.empty())
        name = pkg + "::";
    name += psci->class_identifier()->IDENTIFIER()->getText();
    for (auto* nested : ct->class_identifier())
        if (nested->IDENTIFIER()) name += "::" + nested->IDENTIFIER()->getText();
    return name;
}

// The same name path for a class_scope, `[pkg::]C[::Nested...]::`, which
// spells its class type out (plan.md §6.33 C2) -- without the trailing `::`.
static std::string classScopeName(SvParser::Class_scopeContext* cs)
{
    if (!cs) return "";
    std::string name = packageScopeName(cs->package_scope());
    if (!name.empty()) name += "::";
    bool first = true;
    for (auto* id : cs->class_identifier()) {
        if (!id->IDENTIFIER()) return "";
        if (!first) name += "::";
        name += id->IDENTIFIER()->getText();
        first = false;
    }
    return first ? "" : name;
}

// The identifier of a data_type_or_implicit that is nothing but one
// unqualified, unparameterized name (`b`, or `b [4]` read as packed
// dimensions), else nullptr. In a tf_port_item with no port_identifier this
// is the comma-shorthand ambiguity: `(input int a, b)` parses `b` as the
// *type* of an unnamed argument.
static antlr4::tree::TerminalNode* bareTypeIdentifier(SvParser::Data_type_or_implicitContext* dtoi)
{
    auto* dt = dtoi ? dtoi->data_type() : nullptr;
    if (!dt) return nullptr;
    if (auto* ti = dt->type_identifier())
        return (dt->class_scope() || dt->package_scope()) ? nullptr : ti->IDENTIFIER();
    if (auto* ct = dt->class_type()) {
        auto* psci = ct->ps_class_identifier();
        if (!psci || psci->package_scope() || !ct->parameter_value_assignment().empty() ||
            !ct->class_identifier().empty() || !psci->class_identifier())
            return nullptr;
        return psci->class_identifier()->IDENTIFIER();
    }
    if (auto* cg = dt->ps_covergroup_identifier())
        return (cg->package_scope() || !cg->covergroup_identifier())
                   ? nullptr : cg->covergroup_identifier()->IDENTIFIER();
    return nullptr;
}

// The declared user type of a data_type, *with* any `pkg::`/`Class::`/
// `$unit::` qualifier the source wrote (plan.md §6.30 step A -- previously
// only the bare trailing identifier was kept, so pkg_a::Item and
// pkg_b::Item were indistinguishable). "" for every built-in type and
// anything that isn't a named type reference.
static std::string dataTypeName(SvParser::Data_typeContext* dt)
{
    if (!dt) return "";
    if (auto* ti = dt->type_identifier()) {
        if (!ti->IDENTIFIER()) return "";
        std::string qualifier;
        if (auto* cs = dt->class_scope())
            qualifier = classScopeName(cs);
        else
            qualifier = packageScopeName(dt->package_scope());
        const std::string name = ti->IDENTIFIER()->getText();
        return qualifier.empty() ? name : qualifier + "::" + name;
    }
    if (auto* ct = dt->class_type())
        return classTypeName(ct);
    // `virtual [interface] intf [#(...)] [.mp]`: the interface, then its
    // modport ("intf.mp"); the parameter values are dropped.
    if (auto* ii = dt->interface_identifier(); ii && ii->IDENTIFIER()) {
        std::string name = ii->IDENTIFIER()->getText();
        if (auto* mp = dt->modport_identifier(); mp && mp->IDENTIFIER())
            name += "." + mp->IDENTIFIER()->getText();
        return name;
    }
    return "";
}

// A function's return type as recorded in its detail: the written text,
// except a virtual interface's, which is dataTypeName's "intf[.mp]" (the
// text would run `virtual` into the name).
static std::string returnTypeText(SvParser::Data_type_or_voidContext* dtv)
{
    if (!dtv) return "";
    if (auto* dt = dtv->data_type(); dt && dt->interface_identifier()) return dataTypeName(dt);
    return dtv->getText();
}

// dataTypeName of a data_type_or_implicit ("" for an implicit type).
static std::string userTypeName(SvParser::Data_type_or_implicitContext* dtoi)
{
    return dtoi ? dataTypeName(dtoi->data_type()) : "";
}

// A data_declaration's written data type, nullptr if implicit. The grammar
// has two forms (plan.md §6.39): `var` with a data_type_or_implicit, and a
// data_type without `var`.
static SvParser::Data_typeContext* declaredDataType(SvParser::Data_declarationContext* ctx)
{
    if (auto* dt = ctx->data_type()) return dt;
    auto* dtoi = ctx->data_type_or_implicit();
    return dtoi ? dtoi->data_type() : nullptr;
}

// The qualifier of a net's user type (`pkg::`, `C::`, "" if none). A net
// declaration has its own data type rule (plan.md §6.39), whose only named
// form is `[class_scope | package_scope] type_identifier`.
static std::string netTypeQualifier(SvParser::Net_data_type_or_implicitContext* n)
{
    return n->class_scope() ? classScopeName(n->class_scope())
                            : packageScopeName(n->package_scope());
}

// dataTypeName of a net's data type: the qualified user type, else "".
static std::string netTypeName(SvParser::Net_data_type_or_implicitContext* n)
{
    if (!n || !n->type_identifier() || !n->type_identifier()->IDENTIFIER()) return "";
    const std::string qualifier = netTypeQualifier(n);
    const std::string name = n->type_identifier()->IDENTIFIER()->getText();
    return qualifier.empty() ? name : qualifier + "::" + name;
}

// True for a data_declaration that is really an assignment statement the
// grammar misparsed: its first alternative accepts an implicit type, so a
// block's leading `x = expr;` matches it as a declaration of `x`. The LRM
// only allows an implicit-typed data declaration with `var`, so an implicit
// type with no `var`, no signing and no packed dimension can't be a real
// declaration (plan.md §6.30 step A -- these phantom locals shadowed the
// real declarations in every scoped lookup).
static bool isMisparsedAssignment(SvParser::Data_declarationContext* ctx)
{
    auto* dtoi = ctx->data_type_or_implicit();
    if (!dtoi || dtoi->data_type()) return false;
    if (auto* imp = dtoi->implicit_data_type())
        if (imp->signing() || !imp->packed_dimension().empty()) return false;
    for (auto* child : ctx->children)
        if (auto* term = dynamic_cast<antlr4::tree::TerminalNode*>(child))
            if (term->getText() == "var") return false;
    return true;
}

// The name of a misparsed data_declaration that is really a paren-less call
// statement in a block (`begin t; end`): a lone declarator with no
// dimensions and no `=`. A block's leading `t;` matches block_item_declaration
// before any statement is tried, so it never reaches paren_less_tf_call.
static SvParser::Variable_identifierContext* parenLessCallName(SvParser::Data_declarationContext* ctx)
{
    if (!dynamic_cast<SvParser::Block_item_declarationContext*>(ctx->parent)) return nullptr;
    auto vdas = ctx->list_of_variable_decl_assignments()->variable_decl_assignment();
    if (vdas.size() != 1) return nullptr;
    auto* vda = vdas[0];
    if (!vda->variable_identifier() || !vda->variable_dimension().empty() || vda->expression())
        return nullptr;
    return vda->variable_identifier();
}

// The identifier a variable_decl_assignment declares, whichever alternative
// matched: `v = expr`, `v[] = new[n]` (dynamic_array_new) or `v = new(...)`
// (class_new -- `new(...)` isn't an expression, so a class handle declared
// with its constructor always lands here).
static antlr4::tree::TerminalNode* declaredVariable(SvParser::Variable_decl_assignmentContext* vda)
{
    SvParser::Variable_identifierContext* vi = vda->variable_identifier();
    if (!vi)
        if (auto* d = vda->dynamic_array_variable_identifier()) vi = d->variable_identifier();
    if (!vi)
        if (auto* c = vda->class_variable_identifier()) vi = c->variable_identifier();
    return vi ? vi->IDENTIFIER() : nullptr;
}

// Name of the first variable a variable_decl_assignment list declares, or
// "" -- the owner a struct/union type declared inline in that declaration
// belongs to (`struct {...} s, t;` scopes its members under `s`).
static std::string firstVariableName(SvParser::List_of_variable_decl_assignmentsContext* list)
{
    if (!list || list->variable_decl_assignment().empty()) return "";
    auto* id = declaredVariable(list->variable_decl_assignment(0));
    return id ? id->getText() : "";
}

// The `::`-joined owner path of a struct/union data_type (plan.md §6.30
// step C): the typedef name for `typedef struct {...} name;`, the variable
// for `struct {...} v;`, and `<outer owner>::<member>` for a struct nested
// as a member of another. std::nullopt for any other position (a port or
// parameter type, a cast), where the members aren't recorded.
static std::optional<std::string> structOwnerPath(SvParser::Data_typeContext* dt)
{
    if (!dt) return std::nullopt;
    auto* parent = dt->parent;
    if (auto* td = dynamic_cast<SvParser::Type_declarationContext*>(parent)) {
        if (td->type_identifier().empty() || !td->type_identifier(0)->IDENTIFIER())
            return std::nullopt;
        return td->type_identifier(0)->IDENTIFIER()->getText();
    }
    if (dynamic_cast<SvParser::Data_type_or_implicitContext*>(parent) ||
        dynamic_cast<SvParser::Data_declarationContext*>(parent)) {
        auto* decl = dynamic_cast<SvParser::Data_declarationContext*>(parent);
        if (!decl) decl = dynamic_cast<SvParser::Data_declarationContext*>(parent->parent);
        if (!decl) return std::nullopt;
        auto name = firstVariableName(decl->list_of_variable_decl_assignments());
        if (name.empty()) return std::nullopt;
        return name;
    }
    if (auto* dtov = dynamic_cast<SvParser::Data_type_or_voidContext*>(parent)) {
        auto* member = dynamic_cast<SvParser::Struct_union_memberContext*>(dtov->parent);
        if (!member) return std::nullopt;
        auto outer = structOwnerPath(dynamic_cast<SvParser::Data_typeContext*>(member->parent));
        auto name  = firstVariableName(member->list_of_variable_decl_assignments());
        if (!outer || name.empty()) return std::nullopt;
        return *outer + "::" + name;
    }
    return std::nullopt;
}

// Detail tag for a bare-literal data_type alternative that has its own
// implicit built-in methods but no ParseRecordKind/DB scope (string, event)
// -- see src/lsp/sv_builtin_methods.h for the method tables these tags
// select. userTypeName() above can't see these: 'string'/'event' are bare
// keyword alternatives of data_type (grammar/Sv.g4) with no dedicated
// type_identifier()/class_type() accessor, unlike a real class/interface
// reference. Checking getText() is reliable specifically because these two
// alternatives have exactly one terminal child and no packed_dimension, so
// it yields the bare keyword with nothing else attached. "" for every other
// data_type alternative (built-in scalar types need no tag).
static std::string builtinBareTypeTag(SvParser::Data_typeContext* dt)
{
    if (!dt) return "";
    const std::string text = dt->getText();
    if (text == "string") return CONTAINER_STRING;
    if (text == "event")  return CONTAINER_EVENT;
    // An enum's methods (plan.md §6.70 S2): `enum {A, B} e;`, and through a
    // typedef, whose detail this is too.
    if (dt->getStart() && dt->getStart()->getText() == "enum") return CONTAINER_ENUM;
    return "";
}

// A declarator's layered detail (plan.md §6.15): its container-dimension
// tags, outermost first, then the element's tag or type name.
static std::string layeredDetail(std::vector<std::string> layers, const std::string& element)
{
    if (!element.empty()) layers.push_back(element);
    std::string detail;
    for (size_t i = 0; i < layers.size(); ++i) {
        if (i) detail += ':';
        detail += layers[i];
    }
    return detail;
}

// The container-dimension tags of a typedef's own unpacked dimensions
// (`typedef int q_t[$];`, plan.md §6.70 S1).
static std::vector<std::string> containerDimensionTags(
    const std::vector<SvParser::Variable_dimensionContext*>& dims)
{
    std::vector<std::string> tags;
    for (auto* dim : dims) {
        if (dim->queue_dimension())            tags.push_back(CONTAINER_QUEUE);
        else if (dim->associative_dimension()) tags.push_back(CONTAINER_ASSOC);
        else if (dim->unsized_dimension())     tags.push_back(CONTAINER_DYNAMIC_ARRAY);
        else if (dim->unpacked_dimension())    tags.push_back(CONTAINER_FIXED_ARRAY);
    }
    return tags;
}

// Ordered list of container-dimension tags for a queue/associative-array/
// dynamic-array/fixed-size-array declarator, from its own
// variable_dimension() list (plan.md §6.13, extended to the full list by
// §6.15) -- container-ness lives on the specific declarator, not the
// shared data_type_or_implicit (e.g. "int a[$], b;" tags only `a`).
// Outermost/leftmost dimension first, matching declaration order (e.g.
// "arr[4][$]" -- a fixed array of queues -- yields
// [CONTAINER_FIXED_ARRAY, CONTAINER_QUEUE]): §6.15's whole-chain indexed-
// access resolution peels these off the front one at a time as each `[...]`
// in `arr[i][j]` is consumed. Empty when `vda` has no container/array
// dimension at all.
static std::vector<std::string> containerDimensionTags(SvParser::Variable_decl_assignmentContext* vda)
{
    std::vector<std::string> tags;
    if (vda->unsized_dimension()) tags.push_back(CONTAINER_DYNAMIC_ARRAY); // `v[] = new[n]`
    for (auto& t : containerDimensionTags(vda->variable_dimension())) tags.push_back(std::move(t));
    return tags;
}

// Ordered argument slots for one bare call site's list_of_arguments
// (plan.md §6.23). Grammar:
//   expression? (',' expression?)* (',' '.' IDENTIFIER '(' expression? ')')*
// | '.' IDENTIFIER '(' expression? ')' (',' '.' IDENTIFIER '(' expression? ')')*
// ANTLR flattens both alternatives directly onto ctx's own children (no
// labeled subrule wraps a slot) -- the ordered list of ExpressionContext*/
// literal-token children *is* the slot sequence, read left to right. A
// positional slot's own expression is either present (an ExpressionContext
// child) or elided (nothing between two commas -- the `expression?`
// alternative simply produced no node); a named slot always has an
// IDENTIFIER child bracketed by its own '(' ')' pair -- distinct from the
// call's own enclosing parens, which belong to the parent Tf_callContext,
// not this rule, so they never confuse the scan below.
static std::vector<CallArgSlot> extractArgSlots(SvParser::List_of_argumentsContext* ctx)
{
    std::vector<CallArgSlot> slots;
    if (!ctx) return slots;

    bool expectingSlotStart = true; // true right after '(' or a comma
    size_t n = ctx->children.size();
    for (size_t i = 0; i < n; ) {
        auto* child = ctx->children[i];
        if (dynamic_cast<SvParser::ExpressionContext*>(child)) {
            slots.push_back({CallArgSlot::Kind::Positional});
            expectingSlotStart = false;
            ++i;
            continue;
        }
        auto* term = dynamic_cast<antlr4::tree::TerminalNode*>(child);
        if (!term) { ++i; continue; } // unreachable for this grammar rule
        const std::string text = term->getText();
        if (text == ",") {
            // A comma reached while still expecting a fresh slot (i.e. no
            // expression consumed one since the last comma/'(' ) means the
            // slot between them was elided.
            if (expectingSlotStart) slots.push_back({CallArgSlot::Kind::Elided});
            expectingSlotStart = true;
            ++i;
            continue;
        }
        if (text == ".") {
            // Named slot: '.' IDENTIFIER '(' expression? ')' -- consumed as
            // one unit so its own '(' ')' can never be mistaken for a
            // positional slot boundary by this same loop.
            ++i; // '.'
            std::string name;
            if (i < n) {
                if (auto* idTerm = dynamic_cast<antlr4::tree::TerminalNode*>(ctx->children[i])) {
                    name = idTerm->getText();
                    ++i;
                }
            }
            if (i < n) ++i; // '('
            if (i < n && dynamic_cast<SvParser::ExpressionContext*>(ctx->children[i])) ++i;
            if (i < n) ++i; // ')'
            slots.push_back({CallArgSlot::Kind::Named, name});
            expectingSlotStart = false;
            continue;
        }
        ++i; // defensive: '(' / ')' shouldn't reach here at this loop's top level
    }
    // A dangling trailing comma with nothing after it (`foo(a,)`) elides the
    // final positional slot -- the loop above only catches an elided slot
    // that has something *after* it (a comma at both ends); this is the
    // "nothing after" case.
    if (expectingSlotStart && n > 0)
        slots.push_back({CallArgSlot::Kind::Elided});

    return slots;
}

// Extracts the whole `::`-qualifier from a qualified call identifier's own
// verbatim text (plan.md §6.26), or "" if `idText` has no `::` at all: every
// segment before the *last* `::` -- "T::type_id" for the doubly-qualified
// `T::type_id::create` idiom (`class_scope tf_identifier`, see the Sv.g4
// grammar-quirks table). All of it, not just "type_id": a non-empty scope
// marks the call qualified, and the resolver (lsp/symbol_resolution.h's
// resolveCallees) looks for a type_id declared in T, failing closed when T
// is a type parameter -- keeping only "type_id"
// resolved UVM's `BUSTYPE::type_id::create("t")` against whichever type_id
// the calling file declared (uvm_reg_predictor.svh:141). `idText` comes from
// the token stream (m_tokens->getText), not ctx->getText(), so stray
// inter-token whitespace around a `::` (`Class :: method`) is possible and
// dropped here rather than assumed absent.
static std::string extractCalleeScope(const std::string& idText)
{
    size_t lastSep = idText.rfind("::");
    if (lastSep == std::string::npos) return "";
    std::string scope;
    for (char c : idText.substr(0, lastSep))
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') scope += c;
    return scope;
}

// A simple identifier's text (no select, dot or scope).
static bool isIdentifierText(const std::string& t)
{
    if (t.empty() || !(std::isalpha(static_cast<unsigned char>(t[0])) || t[0] == '_'))
        return false;
    return std::all_of(t.begin(), t.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
    });
}

// The terminals under `tree`, in order.
static void collectTerminals(antlr4::tree::ParseTree* tree,
                             std::vector<antlr4::tree::TerminalNode*>& out)
{
    if (auto* t = dynamic_cast<antlr4::tree::TerminalNode*>(tree)) {
        out.push_back(t);
        return;
    }
    for (auto* child : tree->children) collectTerminals(child, out);
}
static std::vector<antlr4::tree::TerminalNode*> terminals(antlr4::tree::ParseTree* tree)
{
    std::vector<antlr4::tree::TerminalNode*> out;
    collectTerminals(tree, out);
    return out;
}
static antlr4::tree::TerminalNode* firstTerminal(antlr4::tree::ParseTree* tree)
{
    if (auto* t = dynamic_cast<antlr4::tree::TerminalNode*>(tree)) return t;
    for (auto* child : tree->children)
        if (auto* t = firstTerminal(child)) return t;
    return nullptr;
}

// ---------------------------------------------------------------------------
// SvErrorListener — collects ANTLR4 syntax errors into ParseError[]
// ---------------------------------------------------------------------------

class SvErrorListener : public antlr4::BaseErrorListener {
public:
    explicit SvErrorListener(const std::vector<SourceLine>& sourceMap)
        : m_sourceMap(sourceMap) {}

    void syntaxError(antlr4::Recognizer* /*recognizer*/,
                     antlr4::Token* /*offendingSymbol*/,
                     size_t line, size_t charPositionInLine,
                     const std::string& msg,
                     std::exception_ptr /*e*/) override {
        auto [file, origLine] = translateLine(static_cast<int>(line), m_sourceMap);
        int origCol = translateColumn(static_cast<int>(line),
                                       static_cast<int>(charPositionInLine), m_sourceMap);
        m_errors.push_back({origLine, origCol, msg, file});
    }

    const std::vector<ParseError>& errors() const { return m_errors; }

private:
    const std::vector<SourceLine>& m_sourceMap;
    std::vector<ParseError> m_errors;
};

// ---------------------------------------------------------------------------
// SvRecordListener — internal ANTLR4 listener that fills ParseRecord[]
// ---------------------------------------------------------------------------

class SvRecordListener : public SvBaseListener {
public:
    // `tokens` is needed only for verbatim (whitespace-preserving) source
    // text of a function/task parameter's type/default-value (plan.md
    // §6.22 follow-up) -- ctx->getText() strips inter-token whitespace
    // entirely ("input logic [7:0] a" -> "inputlogic[7:0]a"), fine for the
    // short single-token-ish `detail` strings populated elsewhere but not
    // for a multi-token parameter list a person reads character-by-character
    // in a signature-help popup.
    SvRecordListener(const std::vector<SourceLine>& sourceMap,
                      antlr4::CommonTokenStream* tokens, bool collectDocs)
        : m_sourceMap(sourceMap), m_tokens(tokens), m_collectDocs(collectDocs) {}

    const std::vector<ParseRecord>&  records() const { return m_records; }
    const std::vector<ImportRecord>& imports() const { return m_imports; }
    const std::vector<InstantiationRecord>& instantiations() const { return m_instantiations; }
    const std::vector<CallRecord>&   calls() const { return m_calls; }
    const std::vector<TypeRefRecord>& typeRefs() const { return m_typeRefs; }
    const std::vector<BindRecord>& binds() const { return m_binds; }
    // The walker's own checks' errors, each with its check's code:
    // "coverage" (plan.md §6.72 S5), "return" (§6.73 S3).
    const std::vector<ParseError>& coverageErrors() const { return m_coverageErrors; }
    const std::unordered_map<std::string, std::string>& includeScopes() const {
        return m_includeScopes;
    }

    // The first rule entered that starts in an included file is that file's
    // outermost construct, entered while the includer's scope is open (this
    // runs before the rule's own enter pushes any scope of its own).
    void enterEveryRule(antlr4::ParserRuleContext* ctx) override {
        if (!ctx->start) return;
        const int idx = static_cast<int>(ctx->start->getLine()) - 1;
        if (idx < 0 || idx >= static_cast<int>(m_sourceMap.size())) return;
        const std::string& file = m_sourceMap[idx].file;
        if (file == m_lastRuleFile) return;
        m_lastRuleFile = file;
        if (!file.empty()) m_includeScopes.try_emplace(file, currentScopeChain());
    }

    // An included file with no tokens of its own (only `include's or
    // `define's) still has lines, blank in the output. They lie between two
    // tokens, and the scopes open across that gap are the ones open at both
    // tokens: the common prefix of their scope stacks. Before the first
    // token and after the last, that is the seeded scope (walk's
    // initialScope), which `startTokens` / `finishTokens` stand in for.
    void visitTerminal(antlr4::tree::TerminalNode* node) override {
        const antlr4::Token* tok = node->getSymbol();
        if (!tok || tok->getType() == antlr4::Token::EOF) return;
        const int line = static_cast<int>(tok->getLine());
        scopeGapBefore(line);
        m_lastTokenLine   = std::max(m_lastTokenLine, line);
        m_lastTokenScopes = m_scopeStack;
    }
    void startTokens()  { m_lastTokenScopes = m_scopeStack; }
    void finishTokens() { scopeGapBefore(static_cast<int>(m_sourceMap.size()) + 1); }

    // Gives each tokenless included file with lines between the last token
    // and output line `line` (1-based) the scopes open across that gap.
    void scopeGapBefore(int line) {
        const int end = std::min(line - 1, static_cast<int>(m_sourceMap.size()));
        for (int idx = m_lastTokenLine; idx < end; ++idx) {
            const std::string& file = m_sourceMap[idx].file;
            if (file.empty() || m_includeScopes.count(file)) continue;
            size_t n = 0;
            while (n < m_lastTokenScopes.size() && n < m_scopeStack.size() &&
                   m_lastTokenScopes[n] == m_scopeStack[n])
                ++n;
            std::string chain;
            for (size_t i = 0; i < n; ++i) chain += (i ? "::" : "") + m_scopeStack[i];
            m_includeScopes.emplace(file, chain);
        }
    }

    // ---- Scope helpers ----

    std::string currentScope() const {
        return m_scopeStack.empty() ? "" : m_scopeStack.back();
    }

    // Full "::" chain of all enclosing scopes, e.g. "MyModule::MyClass".
    std::string currentScopeChain() const {
        if (m_scopeStack.empty()) return "";
        std::string result = m_scopeStack[0];
        for (size_t i = 1; i < m_scopeStack.size(); ++i)
            result += "::" + m_scopeStack[i];
        return result;
    }

    struct EndPos { int line = 0; int col = 0; };

    void pushScope(const std::string& name) { m_scopeStack.push_back(name); }
    void popScope()                          { if (!m_scopeStack.empty()) m_scopeStack.pop_back(); }

    // Set endLine/endCol on the most-recently-emitted record with the given name.
    void backpatchEnd(const std::string& name, EndPos end) {
        for (int i = static_cast<int>(m_records.size()) - 1; i >= 0; --i) {
            if (m_records[i].name == name) {
                m_records[i].endLine = end.line;
                m_records[i].endCol  = end.col;
                return;
            }
        }
    }

    // ---- Modules ----

    void enterModule_ansi_header(SvParser::Module_ansi_headerContext* ctx) override {
        auto* id = ctx->module_identifier()->IDENTIFIER();
        pushId(ParseRecordKind::Module, id, ctx, currentScope());
    }

    void enterModule_nonansi_header(SvParser::Module_nonansi_headerContext* ctx) override {
        auto* id = ctx->module_identifier()->IDENTIFIER();
        pushId(ParseRecordKind::Module, id, ctx, currentScope());
    }

    void exitModule_declaration(SvParser::Module_declarationContext* ctx) override {
        backpatchEnd(currentScope(), translatedEnd(ctx->stop));
        popScope();
    }

    // ---- Interfaces ----

    void enterInterface_ansi_header(SvParser::Interface_ansi_headerContext* ctx) override {
        auto* id = ctx->interface_identifier()->IDENTIFIER();
        pushId(ParseRecordKind::Interface, id, ctx, currentScope());
    }

    void enterInterface_nonansi_header(SvParser::Interface_nonansi_headerContext* ctx) override {
        auto* id = ctx->interface_identifier()->IDENTIFIER();
        pushId(ParseRecordKind::Interface, id, ctx, currentScope());
    }

    void exitInterface_declaration(SvParser::Interface_declarationContext* ctx) override {
        backpatchEnd(currentScope(), translatedEnd(ctx->stop));
        popScope();
    }

    // ---- Programs ----

    void enterProgram_ansi_header(SvParser::Program_ansi_headerContext* ctx) override {
        auto* id = ctx->program_identifier()->IDENTIFIER();
        pushId(ParseRecordKind::Program, id, ctx, currentScope());
    }

    void enterProgram_nonansi_header(SvParser::Program_nonansi_headerContext* ctx) override {
        auto* id = ctx->program_identifier()->IDENTIFIER();
        pushId(ParseRecordKind::Program, id, ctx, currentScope());
    }

    void exitProgram_declaration(SvParser::Program_declarationContext* ctx) override {
        backpatchEnd(currentScope(), translatedEnd(ctx->stop));
        popScope();
    }

    // ---- Packages ----

    void enterPackage_declaration(SvParser::Package_declarationContext* ctx) override {
        if (ctx->package_identifier().empty()) return;
        auto* id = ctx->package_identifier(0)->IDENTIFIER();
        pushId(ParseRecordKind::Package, id, ctx, currentScope());
    }

    void exitPackage_declaration(SvParser::Package_declarationContext* ctx) override {
        backpatchEnd(currentScope(), translatedEnd(ctx->stop));
        popScope();
    }

    // ---- Classes ----

    void enterClass_declaration(SvParser::Class_declarationContext* ctx) override {
        if (ctx->class_identifier().empty()) return;
        auto* id = ctx->class_identifier(0)->IDENTIFIER();
        const std::string parentClass = classTypeName(ctx->class_type());
        recordTypeRef(ctx->class_type());
        for (auto* ict : ctx->interface_class_type()) recordTypeRef(ict->ps_class_identifier());
        const size_t before = m_records.size();
        pushId(ParseRecordKind::Class, id, ctx, currentScope(), parentClass);
        // plan.md §6.44 S6: the formals a specialization binds, and the
        // actuals `extends B #(...)` passes up.
        if (m_records.size() > before) {
            m_records[before].typeParams = formalParameterNames(ctx->parameter_port_list());
            m_records[before].typeArgs   = classTypeArgs(ctx->class_type());
            m_records[before].implements = interfaceClassNames(ctx->interface_class_type(), 0);
        }
    }

    void exitClass_declaration(SvParser::Class_declarationContext* ctx) override {
        backpatchEnd(currentScope(), translatedEnd(ctx->stop));
        popScope();
    }

    // ---- Class member access ----
    // A class property's or method's `local` / `protected` qualifier is
    // recorded as `access` on the rows the item declares directly in the
    // class's scope (its variables, the method itself) -- never on a
    // method's arguments or locals, which are in the method's own scope.

    void enterClass_property(SvParser::Class_propertyContext* ctx) override {
        beginClassItem(ctx);
        // `const local int j = 4;`: the const-first alternative declares its
        // const_identifier directly (`local const ...` is a data_declaration)
        if (auto* ci = ctx->const_identifier()) {
            auto* dt = ctx->data_type();
            recordTypeRef(dt);
            const std::string bareTag = builtinBareTypeTag(dt);
            pushId(ParseRecordKind::Signal, ci->IDENTIFIER(), ctx, currentScope(),
                   !bareTag.empty() ? bareTag : dataTypeName(dt));
        }
    }
    void exitClass_property(SvParser::Class_propertyContext*) override { endClassItem(); }
    void enterClass_method(SvParser::Class_methodContext* ctx) override { beginClassItem(ctx); }
    void exitClass_method(SvParser::Class_methodContext*) override { endClassItem(); }

    // ---- Interface classes (plan.md §6.16) ----
    // Reuses ParseRecordKind::Class -- no new enum value, no dispatch
    // changes anywhere else (hover/completion/etc. already treat every
    // Class uniformly). An interface class can `extends` more than one
    // other interface class; only the first listed parent is recorded in
    // `detail`, matching the single-inheritance assumption `super.`
    // resolution already makes for ordinary classes project-wide.

    void enterInterface_class_declaration(
        SvParser::Interface_class_declarationContext* ctx) override {
        if (ctx->class_identifier().empty()) return;
        auto* id = ctx->class_identifier(0)->IDENTIFIER();
        std::string parentClass;
        if (!ctx->interface_class_type().empty())
            parentClass = interfaceClassName(ctx->interface_class_type(0));
        for (auto* ict : ctx->interface_class_type()) recordTypeRef(ict->ps_class_identifier());
        const size_t before = m_records.size();
        pushId(ParseRecordKind::Class, id, ctx, currentScope(), parentClass);
        // plan.md §6.52 S3: the interface classes it extends after the first.
        if (m_records.size() > before)
            m_records[before].implements = interfaceClassNames(ctx->interface_class_type(), 1);
    }

    // `pkg::name` or `name` of an interface_class_type, without `#(...)`;
    // "" when it has no identifier.
    std::string interfaceClassName(SvParser::Interface_class_typeContext* ict) {
        if (!ict) return {};
        if (auto* pci = ict->ps_class_identifier())
            if (auto* ci = pci->class_identifier())
                if (auto* pid = ci->IDENTIFIER()) {
                    const auto pkg = packageScopeName(pci->package_scope());
                    return pkg.empty() ? pid->getText() : pkg + "::" + pid->getText();
                }
        return {};
    }

    // interfaceClassName of each of `types` from index `from` on,
    // '\x1F'-joined (plan.md §6.52 S3).
    std::string interfaceClassNames(const std::vector<SvParser::Interface_class_typeContext*>& types,
                                    size_t from) {
        std::string out;
        for (size_t i = from; i < types.size(); ++i) {
            const auto name = interfaceClassName(types[i]);
            if (name.empty()) continue;
            if (!out.empty()) out += '\x1F';
            out += name;
        }
        return out;
    }

    void exitInterface_class_declaration(
        SvParser::Interface_class_declarationContext* ctx) override {
        backpatchEnd(currentScope(), translatedEnd(ctx->stop));
        popScope();
    }

    // ---- Functions ----

    void enterFunction_body_declaration(
        SvParser::Function_body_declarationContext* ctx) override {
        {
            auto* fdt = ctx->function_data_type_or_implicit();
            auto* dtv = fdt ? fdt->data_type_or_void() : nullptr;
            m_returnFrames.push_back(dtv && !dtv->data_type() ? ReturnFrame::VoidFunction
                                                              : ReturnFrame::Function);
        }
        if (ctx->function_identifier().empty()) return;
        auto* id = ctx->function_identifier(0)->IDENTIFIER();
        std::string retType;
        if (auto* fdt = ctx->function_data_type_or_implicit()) {
            retType = fdt->data_type_or_void() ? returnTypeText(fdt->data_type_or_void())
                                               : fdt->getText();
            if (auto* dtv = fdt->data_type_or_void()) recordTypeRef(dtv->data_type());
        }
        if (auto* cs = ctx->class_scope())
            pushOutOfClassBody(ParseRecordKind::Function, id, ctx, cs, retType);
        else
            pushId(ParseRecordKind::Function, id, ctx, currentScope(), retType);
    }

    void exitFunction_body_declaration(SvParser::Function_body_declarationContext* ctx) override {
        m_returnFrames.pop_back();
        backpatchEnd(lastScopeSegment(currentScope()), translatedEnd(bodyStop(ctx, "endfunction")));
        popScope();
    }

    // ---- Class constructors (§6.30 follow-up) ----
    // Recorded as Function `new`, exactly like a method: in-class and
    // out-of-class (`function C::new`) bodies push a scope frame so the
    // constructor's arguments and locals nest under `<class>::new`; the
    // extern prototype pops its frame at once, like enterFunction_prototype.

    static antlr4::tree::TerminalNode* newKeyword(antlr4::ParserRuleContext* ctx) {
        for (auto* child : ctx->children)
            if (auto* t = dynamic_cast<antlr4::tree::TerminalNode*>(child); t && t->getText() == "new")
                return t;
        return nullptr;
    }

    void enterClass_constructor_declaration(
        SvParser::Class_constructor_declarationContext* ctx) override {
        m_returnFrames.push_back(ReturnFrame::Constructor);
        auto* id = newKeyword(ctx);
        if (!id) return;
        if (auto* cs = ctx->class_scope())
            pushOutOfClassBody(ParseRecordKind::Function, id, ctx, cs);
        else
            pushId(ParseRecordKind::Function, id, ctx, currentScope());
    }

    void exitClass_constructor_declaration(
        SvParser::Class_constructor_declarationContext* ctx) override {
        m_returnFrames.pop_back();
        if (!newKeyword(ctx)) return;
        backpatchEnd(lastScopeSegment(currentScope()), translatedEnd(bodyStop(ctx, "endfunction")));
        popScope();
    }

    void enterClass_constructor_prototype(
        SvParser::Class_constructor_prototypeContext* ctx) override {
        pushId(ParseRecordKind::Function, newKeyword(ctx), ctx, currentScope());
    }

    void exitClass_constructor_prototype(
        SvParser::Class_constructor_prototypeContext* ctx) override {
        if (newKeyword(ctx)) popScope();
    }

    // ---- `bind` (plan.md §6.74 S1, LRM 23.11) ----
    // The directive's target and instantiation, and -- for a module or
    // interface target -- its Instance row in the target's scope: the
    // instance is as if written at the end of the target (23.11).
    void enterBind_directive(SvParser::Bind_directiveContext* ctx) override {
        BindRecord b;
        b.scope = currentScopeChain();
        const auto [file, line, col] = tokenPos(ctx->start);
        b.file = file;
        b.line = line;
        b.column = col;
        if (ctx->stop) {
            const auto [efile, eline, ecol] = tokenPos(ctx->stop);
            b.endLine = eline;
            b.endColumn = ecol + static_cast<int>(ctx->stop->getText().size());
        }
        antlr4::ParserRuleContext* target = nullptr;
        if (auto* ts = ctx->bind_target_scope()) {
            target = ts;
        } else if (auto* ti = ctx->bind_target_instance()) {
            target = ti->hierarchical_identifier();
            b.instanceForm = true;
        }
        if (target) {
            b.target = target->getText();
            const auto [tf, tl, tc] = tokenPos(target->start);
            b.targetLine = tl;
            b.targetColumn = tc;
        }
        if (auto* list = ctx->bind_target_instance_list())
            for (auto* ti : list->bind_target_instance()) b.targetInstances.push_back(ti->getText());
        if (auto* bi = ctx->bind_instantiation()) {
            antlr4::tree::TerminalNode* typeId = nullptr;
            SvParser::Name_of_instanceContext* noi = nullptr;
            auto firstName = [](const std::vector<SvParser::Hierarchical_instanceContext*>& v) {
                return v.empty() ? nullptr : v[0]->name_of_instance();
            };
            if (auto* mi = bi->module_instantiation()) {
                typeId = mi->module_identifier() ? mi->module_identifier()->IDENTIFIER() : nullptr;
                noi = firstName(mi->hierarchical_instance());
            } else if (auto* ii = bi->interface_instantiation()) {
                typeId = ii->interface_identifier() ? ii->interface_identifier()->IDENTIFIER()
                                                    : nullptr;
                noi = firstName(ii->hierarchical_instance());
            } else if (auto* pi = bi->program_instantiation()) {
                typeId = pi->program_identifier() ? pi->program_identifier()->IDENTIFIER() : nullptr;
                noi = firstName(pi->hierarchical_instance());
            } else if (auto* ci = bi->checker_instantiation()) {
                if (auto* pc = ci->ps_checker_identifier()) b.instType = pc->getText();
                noi = ci->name_of_instance();
            }
            if (typeId) b.instType = typeId->getText();
            if (noi && noi->instance_identifier() && noi->instance_identifier()->IDENTIFIER()) {
                auto* id = noi->instance_identifier()->IDENTIFIER();
                b.instName = id->getText();
                const auto [nf, nl, nc] = tokenPos(id->getSymbol());
                b.instLine = nl;
                b.instColumn = nc;
            }
        }
        if (!b.instanceForm) m_bindTarget = b.target;
        m_binds.push_back(std::move(b));
    }
    void exitBind_directive(SvParser::Bind_directiveContext*) override { m_bindTarget.clear(); }

    // A token's original {file, line, column}.
    std::tuple<std::string, int, int> tokenPos(antlr4::Token* tok) const {
        if (!tok) return {"", 0, 0};
        const int compiledLine = static_cast<int>(tok->getLine());
        auto [file, line] = translateLine(compiledLine, m_sourceMap);
        const int col = translateColumn(compiledLine,
                                        static_cast<int>(tok->getCharPositionInLine()), m_sourceMap);
        return {file, line, col};
    }

    // ---- `return` (plan.md §6.73 S3, LRM 13.4.1) ----
    // A non-void function's `return` has a value; a void function's, a
    // constructor's and a task's has none. A randsequence's `return`
    // (18.17.6) ends a production: not checked.
    void enterRandsequence_statement(SvParser::Randsequence_statementContext*) override {
        m_returnFrames.push_back(ReturnFrame::Randsequence);
    }
    void exitRandsequence_statement(SvParser::Randsequence_statementContext*) override {
        m_returnFrames.pop_back();
    }
    void enterJump_statement(SvParser::Jump_statementContext* ctx) override {
        if (m_returnFrames.empty() || !ctx->start || ctx->start->getText() != "return") return;
        const bool value = ctx->expression() != nullptr;
        const char* message = nullptr;
        switch (m_returnFrames.back()) {
        case ReturnFrame::Function:
            if (!value) message = "a non-void function's return needs a value (LRM 13.4.1)";
            break;
        case ReturnFrame::VoidFunction:
            if (value) message = "a void function's return has no value (LRM 13.4.1)";
            break;
        case ReturnFrame::Constructor:
            if (value) message = "a constructor's return has no value (LRM 8.7)";
            break;
        case ReturnFrame::Task:
            if (value) message = "a task's return has no value (LRM 13.3)";
            break;
        case ReturnFrame::Randsequence:
            break;
        }
        if (message) walkerCheckError(ctx->start, 6, message, "return");
    }

    // ---- Function/task prototypes -- no body (plan.md §6.16) ----
    // Covers pure virtual, extern, and interface-class methods (all reach
    // function_prototype/task_prototype via method_prototype), plus DPI
    // imports (dpi_function_proto/dpi_task_proto reduce to the same two
    // rules) -- one listener pair for all four shapes, no per-context
    // dispatch needed. pushId() unconditionally pushes a scope frame for a
    // Function/Task record on the assumption a body will eventually pop it
    // (exitFunction_body_declaration/exitTask_body_declaration); a
    // prototype has no body, so its own exit listener must pop that frame
    // immediately here instead, or every symbol declared afterward in the
    // file would be wrongly nested under it. No backpatchEnd call is
    // needed (unlike the body-form exits): a leaf/no-body record correctly
    // keeps endLine == 0, already ParseRecord::endLine's convention for
    // Port/Signal/Parameter/Macro.

    void enterFunction_prototype(SvParser::Function_prototypeContext* ctx) override {
        auto* fid = ctx->function_identifier();
        if (!fid) return;
        std::string retType;
        if (auto* dtv = ctx->data_type_or_void()) {
            retType = returnTypeText(dtv);
            recordTypeRef(dtv->data_type());
        }
        pushId(ParseRecordKind::Function, fid->IDENTIFIER(), ctx, currentScope(), retType);
    }

    void exitFunction_prototype(SvParser::Function_prototypeContext*) override {
        popScope();
    }

    // ---- Tasks ----

    void enterTask_body_declaration(
        SvParser::Task_body_declarationContext* ctx) override {
        m_returnFrames.push_back(ReturnFrame::Task);
        if (ctx->task_identifier().empty()) return;
        auto* id = ctx->task_identifier(0)->IDENTIFIER();
        if (auto* cs = ctx->class_scope())
            pushOutOfClassBody(ParseRecordKind::Task, id, ctx, cs);
        else
            pushId(ParseRecordKind::Task, id, ctx, currentScope());
    }

    void exitTask_body_declaration(SvParser::Task_body_declarationContext* ctx) override {
        m_returnFrames.pop_back();
        backpatchEnd(lastScopeSegment(currentScope()), translatedEnd(bodyStop(ctx, "endtask")));
        popScope();
    }

    void enterTask_prototype(SvParser::Task_prototypeContext* ctx) override {
        auto* tid = ctx->task_identifier();
        if (!tid) return;
        pushId(ParseRecordKind::Task, tid->IDENTIFIER(), ctx, currentScope());
    }

    void exitTask_prototype(SvParser::Task_prototypeContext*) override {
        popScope();
    }

    // ---- Function/task parameters (plan.md §6.22 follow-up) ----
    // Reuses ParseRecordKind::Port -- a function/task parameter is
    // semantically the same shape a module port already is (name +
    // direction + type), so SignatureHelpProvider's existing
    // findSymbolsInScope(scope) -> filter-to-Port -> sort-by-(line,col)
    // pipeline works unchanged for these too. Fires while the enclosing
    // function/task's own scope is already on the stack (pushId already
    // pushed it in enter*_body_declaration/enter*_prototype above, which run
    // before their children), so currentScopeChain() here is
    // "...::funcName", exactly matching a module's own ports being scoped to
    // "...::moduleName".
    void enterTf_port_item(SvParser::Tf_port_itemContext* ctx) override {
        // Direction and type can be inherited from earlier arguments
        // (comma shorthand), so resolve the list up to this item.
        auto* list = dynamic_cast<SvParser::Tf_port_listContext*>(ctx->parent);
        if (!list) return;
        TfPort port;
        for (auto* item : list->tf_port_item()) {
            port = effectiveTfPort(item, port, list);
            if (item == ctx) break;
        }
        recordTypeRef(port.ownType); // an unnamed prototype argument's type too
        if (!port.name) return; // no name -- nothing to record
        const std::string& dir  = port.dir;
        const std::string& type = port.type;

        // Only call out a non-default direction in the label -- the
        // overwhelming majority of real parameters are plain (implicit
        // `input`), and showing it on every single one would be noise
        // ("input int width, input bit valid, ..."); `output`/`inout`/`ref`/
        // `const ref` are genuinely informative, so those are kept.
        std::string prefix = (dir == "input") ? type
                            : type.empty()     ? dir
                                                : dir + " " + type;

        // Unpacked dimensions and a default value are rendered *after* the
        // name ("C q[$]", "int width = 8"), unlike direction/type which
        // precede it -- stored past a sentinel byte (never produced by real
        // SV source) so portLabel() in symbol_utils.cpp can split
        // prefix/suffix back apart, and portValueType() can tell `q.` is a
        // queue. Module/interface/program ports never contain this
        // sentinel, so their existing "<direction> <name>" rendering is
        // unaffected.
        std::string suffix;
        for (auto* dim : ctx->variable_dimension()) suffix += m_tokens->getText(dim);
        if (auto* expr = ctx->expression()) suffix += " = " + m_tokens->getText(expr);
        std::string detail = prefix;
        if (!suffix.empty()) detail += PARAM_DEFAULT_VALUE_SEP + suffix;

        const size_t before = m_records.size();
        pushId(ParseRecordKind::Port, port.name, ctx, currentScope(), detail);
        setTypeArgs(before, port.typeArgs);
    }

    // Non-ANSI subroutine arguments, `function void f; input string name;
    // input int a, b = 2; ...` (plan.md §6.68): Port rows, as
    // enterTf_port_item records the ANSI ones, in the subroutine's scope.
    void enterTf_port_declaration(SvParser::Tf_port_declarationContext* ctx) override {
        auto* ids = ctx->list_of_tf_variable_identifiers();
        if (!ids) return;
        const std::string dir = ctx->tf_port_direction() ? m_tokens->getText(ctx->tf_port_direction())
                                                         : "input";
        auto* dtoi = ctx->data_type_or_implicit();
        std::string type = dtoi ? m_tokens->getText(dtoi) : "";
        if (type.empty()) type = "logic";
        if (dtoi) recordTypeRef(dtoi->data_type());
        const std::string prefix = dir == "input" ? type : dir + " " + type;
        const std::string typeArgs = dtoi ? dataTypeArgs(dtoi->data_type()) : "";
        // The identifiers, each with the dimensions and default after it.
        antlr4::tree::TerminalNode* name = nullptr;
        antlr4::ParserRuleContext* at = nullptr;
        std::string suffix;
        auto flush = [&] {
            if (!name) return;
            std::string detail = prefix;
            if (!suffix.empty()) detail += PARAM_DEFAULT_VALUE_SEP + suffix;
            const size_t before = m_records.size();
            pushId(ParseRecordKind::Port, name, at, currentScope(), detail);
            setTypeArgs(before, typeArgs);
        };
        for (auto* child : ids->children) {
            if (auto* pid = dynamic_cast<SvParser::Port_identifierContext*>(child)) {
                flush();
                name = pid->IDENTIFIER();
                at = ctx;
                suffix.clear();
            } else if (auto* dim = dynamic_cast<SvParser::Variable_dimensionContext*>(child)) {
                suffix += m_tokens->getText(dim);
            } else if (auto* expr = dynamic_cast<SvParser::ExpressionContext*>(child)) {
                suffix += " = " + m_tokens->getText(expr);
            }
        }
        flush();
    }

    // ---- Ports (ANSI style) ----

    void enterAnsi_port_declaration(
        SvParser::Ansi_port_declarationContext* ctx) override {
        auto* portId = ctx->port_identifier();
        if (!portId) return;
        // Extract direction and type from whichever header is present --
        // net_port_header/variable_port_header are mutually exclusive
        // alternatives of the same rule, so at most one is ever non-null.
        // interface_port_header carries no separate type: the header's own
        // interface name already *is* the port's type.
        std::string dir;
        std::string type;
        if (auto* nh = ctx->net_port_header()) {
            if (auto* pd = nh->port_direction()) dir = pd->getText();
            if (auto* npt = nh->net_port_type()) {
                type = m_tokens->getText(npt);
                if (auto* nti = npt->net_type_identifier())
                    recordTypeRef(nti->IDENTIFIER(), "");
                else if (auto* dt = npt->data_type())
                    recordTypeRef(dt);
            }
        } else if (auto* vh = ctx->variable_port_header()) {
            if (auto* pd = vh->port_direction()) dir = pd->getText();
            if (auto* vpt = vh->variable_port_type()) {
                type = m_tokens->getText(vpt);
                if (auto* vdt = vpt->var_data_type())
                    recordTypeRef(vdt->data_type() ? vdt->data_type()
                                  : vdt->data_type_or_implicit()
                                      ? vdt->data_type_or_implicit()->data_type()
                                      : nullptr);
            }
        } else if (auto* ih = ctx->interface_port_header()) {
            type = m_tokens->getText(ih); // "intf", "intf.mp", "interface"
            if (auto* ii = ih->interface_identifier()) recordTypeRef(ii->IDENTIFIER(), "");
        }
        if (dir.empty())
            if (auto* pd = ctx->port_direction()) dir = pd->getText();

        std::string prefix = type.empty() ? dir
                            : dir.empty() ? type
                                          : dir + " " + type;

        // A default value on a module port (`input int width = 8`) was
        // previously silently dropped, the same "detail only ever carried
        // direction" gap as the missing type -- rendered the same way
        // enterTf_port_item already does (after the name, split back apart
        // by portLabel() via PARAM_DEFAULT_VALUE_SEP).
        std::string detail = prefix;
        if (auto* ce = ctx->constant_expression()) {
            detail += PARAM_DEFAULT_VALUE_SEP;
            detail += " = " + m_tokens->getText(ce);
        }

        pushId(ParseRecordKind::Port, portId->IDENTIFIER(), ctx, currentScope(), detail);
    }

    // ---- Signals: variable declarations ----

    void enterData_declaration(SvParser::Data_declarationContext* ctx) override {
        auto* list = ctx->list_of_variable_decl_assignments();
        if (!list) return;
        if (isMisparsedAssignment(ctx)) {
            if (auto* id = parenLessCallName(ctx)) recordCall(id, nullptr);
            return;
        }
        auto* declType = declaredDataType(ctx);
        recordTypeRef(declType);
        const std::string typeName = dataTypeName(declType);
        const std::string bareTag  = builtinBareTypeTag(declType);
        // Element tag/type text to append after any container-dimension
        // tags below -- bareTag ($string/$event) wins over a genuine
        // class/interface typeName the same way it always has (a built-in
        // bare-literal data_type alternative can never also carry a
        // type_identifier()/class_type() accessor, so at most one of these
        // is ever non-empty).
        const std::string elementTag = !bareTag.empty() ? bareTag : typeName;
        const std::string typeArgs = dataTypeArgs(declType);
        for (auto* vda : list->variable_decl_assignment()) {
            auto* id = declaredVariable(vda);
            if (!id) continue;
            // Layered detail (plan.md §6.15): every container-dimension tag
            // on this declarator, outermost first, followed by the element
            // type/tag if known -- e.g. "$fixed_array:$queue:MyClass" for
            // "MyClass arr[4][$]", or just "$queue" for "int q[$]" (no
            // element tag: a built-in scalar has none). A declarator with
            // no container dimensions at all falls back to elementTag alone
            // (single layer), unchanged from §6.10/§6.13's original
            // behavior.
            std::vector<std::string> layers = containerDimensionTags(vda);
            if (!elementTag.empty()) layers.push_back(elementTag);
            std::string detail;
            for (size_t i = 0; i < layers.size(); ++i) {
                if (i) detail += ':';
                detail += layers[i];
            }
            const size_t before = m_records.size();
            pushId(ParseRecordKind::Signal, id, vda, currentScope(), detail);
            setTypeArgs(before, typeArgs);
        }
    }

    // ---- Signals: net declarations ----

    void enterNet_declaration(SvParser::Net_declarationContext* ctx) override {
        // A bare `MyClass foo;` is grammatically ambiguous between
        // data_declaration (MyClass classified as a data_type's
        // type_identifier) and this rule's own alt 2 (MyClass classified as
        // a net_type_identifier — a user-defined nettype); this grammar
        // resolves that case here, not in enterData_declaration. Only alt 2
        // sets net_type_identifier(); alt 1's ordinary net_type ... data_type
        // form still goes through the normal userTypeName() path.
        const std::string typeName = ctx->net_type_identifier()
            ? ctx->net_type_identifier()->IDENTIFIER()->getText()
            : netTypeName(ctx->net_data_type_or_implicit());
        if (auto* nti = ctx->net_type_identifier())
            recordTypeRef(nti->IDENTIFIER(), "");
        else if (auto* ndt = ctx->net_data_type_or_implicit(); ndt && ndt->type_identifier())
            recordTypeRef(ndt->type_identifier()->IDENTIFIER(), netTypeQualifier(ndt));

        // Form 1: comma-separated assignment list. Each declarator's
        // unpacked dimensions are fixed-size array layers, as in
        // enterData_declaration (`MyClass objs[4]` lands here).
        // `C #(x) v;` at module level reads as a user nettype with a delay
        // (`#(x)`): for a class, that delay is its one actual (plan.md
        // §6.45 S1). Two or more actuals, or a named one, aren't a delay,
        // and go through enterData_declaration.
        std::string typeArgs;
        if (auto* dc = ctx->delay_control(); dc && ctx->net_type_identifier())
            if (auto* mtm = dc->mintypmax_expression()) {
                typeArgs = argText(mtm);
                recordValueOrTypeRef(mtm); // the actual (plan.md §6.48 S2)
            }
        if (auto* list = ctx->list_of_net_decl_assignments()) {
            for (auto* nda : list->net_decl_assignment()) {
                auto* ni = nda->net_identifier();
                if (!ni || !ni->IDENTIFIER()) continue;
                std::string detail;
                for (size_t i = 0; i < nda->unpacked_dimension().size(); ++i)
                    detail += std::string(detail.empty() ? "" : ":") + CONTAINER_FIXED_ARRAY;
                if (!typeName.empty()) detail += (detail.empty() ? "" : ":") + typeName;
                const size_t before = m_records.size();
                pushId(ParseRecordKind::Signal, ni->IDENTIFIER(), nda, currentScope(), detail);
                setTypeArgs(before, typeArgs);
            }
        }
        // Form 2: bare net_identifier list (alternative grammar production)
        for (auto* ni : ctx->net_identifier()) {
            if (ni->IDENTIFIER())
                pushId(ParseRecordKind::Signal, ni->IDENTIFIER(), ctx, currentScope(), typeName);
        }
    }

    // ---- Typedefs, enum literals, struct/union members, genvars (§6.30 step C) ----

    void enterType_declaration(SvParser::Type_declarationContext* ctx) override {
        const auto ids = ctx->type_identifier();
        if (ctx->data_type()) { // typedef <data_type> name;
            recordTypeRef(ctx->data_type());
            if (!ids.empty()) {
                // `typedef int q_t[$];` is a queue, `typedef string s_t;` a
                // string, `typedef enum {...} e_t;` an enum: tagged as a
                // variable of that type is (plan.md §6.70 S1, S2).
                const std::string bareTag = builtinBareTypeTag(ctx->data_type());
                const size_t before = m_records.size();
                pushId(ParseRecordKind::Typedef, ids[0]->IDENTIFIER(), ctx, currentScope(),
                       layeredDetail(containerDimensionTags(ctx->variable_dimension()),
                                     !bareTag.empty() ? bareTag
                                                      : dataTypeName(ctx->data_type())));
                setTypeArgs(before, dataTypeArgs(ctx->data_type()));
            }
        } else if (ctx->interface_instance_identifier()) { // typedef intf.T name;
            if (ids.size() >= 2)
                pushId(ParseRecordKind::Typedef, ids[1]->IDENTIFIER(), ctx, currentScope(),
                       ids[0]->getText());
        } else if (!ids.empty()) { // forward: typedef [class|enum|...] name;
            // detail: the forward keyword(s), `type` when none is written
            // (isForwardTypedefDetail).
            std::string keyword;
            for (auto* child : ctx->children) {
                auto* term = dynamic_cast<antlr4::tree::TerminalNode*>(child);
                if (!term) continue;
                const std::string text = term->getText();
                if (text == "typedef" || text == ";") continue;
                keyword += keyword.empty() ? text : " " + text;
            }
            pushId(ParseRecordKind::Typedef, ids[0]->IDENTIFIER(), ctx, currentScope(),
                   keyword.empty() ? "type" : keyword);
        }
    }

    void enterEnum_name_declaration(SvParser::Enum_name_declarationContext* ctx) override {
        auto* ei = ctx->enum_identifier();
        if (!ei) return;
        // detail: the enum's typedef name, if it has one.
        std::string typeName;
        if (auto* dt = dynamic_cast<SvParser::Data_typeContext*>(ctx->parent))
            if (auto* td = dynamic_cast<SvParser::Type_declarationContext*>(dt->parent))
                if (!td->type_identifier().empty())
                    typeName = td->type_identifier(0)->getText();
        pushId(ParseRecordKind::EnumLiteral, ei->IDENTIFIER(), ctx, currentScope(), typeName);
    }

    void enterStruct_union_member(SvParser::Struct_union_memberContext* ctx) override {
        auto owner = structOwnerPath(dynamic_cast<SvParser::Data_typeContext*>(ctx->parent));
        if (!owner) return;
        const std::string chain = currentScopeChain();
        const std::string scope = chain.empty() ? *owner : chain + "::" + *owner;
        if (auto* dtv = ctx->data_type_or_void()) recordTypeRef(dtv->data_type());
        auto* memberType = ctx->data_type_or_void() ? ctx->data_type_or_void()->data_type() : nullptr;
        const std::string bareTag = builtinBareTypeTag(memberType);
        const std::string typeName = !bareTag.empty() ? bareTag : dataTypeName(memberType);
        auto* list = ctx->list_of_variable_decl_assignments();
        if (!list) return;
        // A member's container dimensions and built-in tag, as a
        // variable's (plan.md §6.70 S3): `int q[$];` in a struct is a queue.
        for (auto* vda : list->variable_decl_assignment())
            if (auto* id = declaredVariable(vda))
                pushIdInScope(ParseRecordKind::Member, id, ctx, scope, currentScope(),
                              layeredDetail(containerDimensionTags(vda), typeName));
    }

    // A class's constraint blocks and prototypes (plan.md §6.70 S4):
    // `obj.c.constraint_mode(0)` names one. An extern constraint's
    // out-of-class body isn't a second row: its prototype is the one.
    void enterConstraint_declaration(SvParser::Constraint_declarationContext* ctx) override {
        if (auto* id = ctx->constraint_identifier(); id && id->IDENTIFIER())
            pushId(ParseRecordKind::Constraint, id->IDENTIFIER(), ctx, currentScope());
    }
    void enterConstraint_prototype(SvParser::Constraint_prototypeContext* ctx) override {
        if (auto* id = ctx->constraint_identifier(); id && id->IDENTIFIER())
            pushId(ParseRecordKind::Constraint, id->IDENTIFIER(), ctx, currentScope());
    }

    void enterCovergroup_declaration(SvParser::Covergroup_declarationContext* ctx) override {
        m_cov = CovergroupState{};
        m_cov.inside = true;
        if (ctx->covergroup_identifier().empty()) return;
        auto* id = ctx->covergroup_identifier(0)->IDENTIFIER();
        pushId(ParseRecordKind::Covergroup, id, ctx, currentScope());
        if (!id) return;
        const std::string chain = currentScopeChain();
        m_cov.scope = chain.empty() ? id->getText() : chain + "::" + id->getText();
    }
    void exitCovergroup_declaration(SvParser::Covergroup_declarationContext*) override {
        m_cov = CovergroupState{};
    }

    // plan.md §6.72 S6: coverpoints and crosses, scoped by their covergroup.
    // An unlabelled coverpoint on one variable is named after it (LRM 19.5).
    void enterCover_point(SvParser::Cover_pointContext* ctx) override {
        m_cov.level = COV_COVERPOINT;
        m_cov.target = ctx;
        if (m_cov.scope.empty()) return;
        if (auto* label = ctx->cover_point_identifier()) {
            pushIdInScope(ParseRecordKind::Coverpoint, label->IDENTIFIER(), ctx, m_cov.scope);
        } else if (auto* e = ctx->expression(0); e && isIdentifierText(e->getText())) {
            if (auto* id = dynamic_cast<antlr4::tree::TerminalNode*>(
                    e->getToken(SvParser::IDENTIFIER, 0)))
                pushIdInScope(ParseRecordKind::Coverpoint, id, ctx, m_cov.scope);
            else if (auto* t = firstTerminal(e); t && t->getText() == e->getText())
                pushIdInScope(ParseRecordKind::Coverpoint, t, ctx, m_cov.scope);
        }
    }
    void exitCover_point(SvParser::Cover_pointContext*) override {
        m_cov.level = COV_COVERGROUP;
        m_cov.target = nullptr;
    }
    void enterCover_cross(SvParser::Cover_crossContext* ctx) override {
        m_cov.level = COV_CROSS;
        m_cov.target = ctx;
        if (auto* label = ctx->cross_identifier(); label && !m_cov.scope.empty())
            pushIdInScope(ParseRecordKind::Cross, label->IDENTIFIER(), ctx, m_cov.scope);
    }
    void exitCover_cross(SvParser::Cover_crossContext*) override {
        m_cov.level = COV_COVERGROUP;
        m_cov.target = nullptr;
    }

    // plan.md §6.72 S5: `option.m = ...;` / `type_option.m = ...;` in a
    // covergroup definition -- the head, the member, the level it is set at
    // (Tables 19-2, 19-4), and each option set once per covergroup,
    // coverpoint or cross (19.7).
    void enterCoverage_option(SvParser::Coverage_optionContext* ctx) override {
        auto* head = ctx->IDENTIFIER();
        if (!head) return;
        const std::string headText = head->getText();
        if (headText != "option" && headText != "type_option") {
            coverageError(head->getSymbol(), headText.size(),
                          "expected 'option' or 'type_option', not '" + headText + "'");
            return;
        }
        auto* mid = ctx->member_identifier();
        auto* memberTok = mid ? firstTerminal(mid) : nullptr;
        if (!memberTok) return;
        const bool typeOption = headText == "type_option";
        const std::string member = memberTok->getText();
        const char* table = typeOption ? "LRM Table 19-3" : "LRM Table 19-1";
        const auto* opt = findCoverageOption(typeOption, member);
        if (!opt) {
            coverageError(memberTok->getSymbol(), member.size(),
                          "'" + member + "' is not a coverage " +
                              (typeOption ? "type option" : "option") + " (" + table + ")");
            return;
        }
        const auto level = static_cast<CoverageLevel>(m_cov.level);
        if (!(opt->levels & level)) {
            coverageError(memberTok->getSymbol(), member.size(),
                          headText + "." + member + " can't be set in a " +
                              std::string(coverageLevelName(level)) + " (" +
                              (typeOption ? "LRM Table 19-4" : "LRM Table 19-2") + ")");
            return;
        }
        const auto key = std::make_tuple(m_cov.target, typeOption, member);
        const int line = static_cast<int>(memberTok->getSymbol()->getLine());
        if (auto [it, fresh] = m_cov.set.try_emplace(key, line); !fresh) {
            coverageError(memberTok->getSymbol(), member.size(),
                          headText + "." + member + " is already set on line " +
                              std::to_string(translateLine(it->second, m_sourceMap).second) +
                              " (LRM 19.7)");
        }
    }

    // A definition-only option assigned procedurally: `cg.option.per_instance
    // = 1;`, `cg_t::type_option.strobe = 1;` (19.7, 19.7.1; plan.md §6.72
    // S5). By the name alone: `.option.<one of those>` is no struct path
    // anyone writes.
    void enterVariable_lvalue(SvParser::Variable_lvalueContext* ctx) override {
        if (m_cov.inside || !ctx->hierarchical_variable_identifier()) return;
        auto* hvi = ctx->hierarchical_variable_identifier();
        const std::string text = hvi->getText();
        const size_t lastDot = text.rfind('.');
        if (lastDot == std::string::npos) return;
        const std::string member = text.substr(lastDot + 1);
        size_t headStart = text.find_last_of(".:", lastDot - 1);
        headStart = headStart == std::string::npos ? 0 : headStart + 1;
        std::string head = text.substr(headStart, lastDot - headStart);
        if (headStart == 0 && ctx->class_scope()) {
            // `g1::type_option.strobe`: the head follows the class scope.
        } else if (headStart == 0) {
            return; // a bare `option.x`: no covergroup in front
        }
        if (head != "option" && head != "type_option") return;
        const auto* opt = findCoverageOption(head == "type_option", member);
        if (!opt || !opt->definitionOnly) return;
        antlr4::tree::TerminalNode* last = nullptr;
        for (auto* t : terminals(hvi))
            if (t->getText() == member) last = t;
        if (!last) return;
        coverageError(last->getSymbol(), member.size(),
                      head + "." + member +
                          " can only be set in the covergroup definition (LRM 19.7)");
    }

    // ---- Leaf declarations a package can export (plan.md §6.37) ----

    // `nettype T name;` declares a type, as a typedef does: a Typedef row
    // whose detail is T. `nettype [scope::]T alias;` names an existing one.
    void enterNet_type_declaration(SvParser::Net_type_declarationContext* ctx) override {
        const auto ids = ctx->net_type_identifier();
        if (ctx->data_type()) {
            recordTypeRef(ctx->data_type());
            if (!ids.empty())
                pushId(ParseRecordKind::Typedef, ids[0]->IDENTIFIER(), ctx, currentScope(),
                       dataTypeName(ctx->data_type()));
        } else if (ids.size() >= 2) {
            const std::string qualifier = ctx->class_scope()
                                              ? classScopeName(ctx->class_scope())
                                              : packageScopeName(ctx->package_scope());
            recordTypeRef(ids[0]->IDENTIFIER(), qualifier);
            pushId(ParseRecordKind::Typedef, ids[1]->IDENTIFIER(), ctx, currentScope(),
                   (qualifier.empty() ? "" : qualifier + "::") + ids[0]->getText());
        }
    }

    // A sequence, property or let is a scope (plan.md §6.49 S4): its
    // formal arguments and local variables are declared in it.
    void enterAssertionScope(ParseRecordKind kind, antlr4::tree::TerminalNode* id,
                             antlr4::ParserRuleContext* ctx) {
        if (!id) {
            m_assertionScopes.push_back(-1);
            return;
        }
        m_assertionScopes.push_back(static_cast<int>(m_records.size()));
        pushId(kind, id, ctx, currentScope());
        pushScope(id->getText());
    }
    void exitAssertionScope(antlr4::ParserRuleContext* ctx) {
        if (m_assertionScopes.empty()) return;
        const int i = m_assertionScopes.back();
        m_assertionScopes.pop_back();
        if (i < 0) return;
        const EndPos end = translatedEnd(ctx->stop);
        if (static_cast<size_t>(i) < m_records.size()) {
            m_records[i].endLine = end.line;
            m_records[i].endCol  = end.col;
        }
        popScope();
    }

    void enterSequence_declaration(SvParser::Sequence_declarationContext* ctx) override {
        enterAssertionScope(ParseRecordKind::Sequence,
                            ctx->sequence_identifier().empty()
                                ? nullptr
                                : ctx->sequence_identifier(0)->IDENTIFIER(),
                            ctx);
    }
    void exitSequence_declaration(SvParser::Sequence_declarationContext* ctx) override {
        exitAssertionScope(ctx);
    }

    void enterProperty_declaration(SvParser::Property_declarationContext* ctx) override {
        enterAssertionScope(ParseRecordKind::Property,
                            ctx->property_identifier().empty()
                                ? nullptr
                                : ctx->property_identifier(0)->IDENTIFIER(),
                            ctx);
    }
    void exitProperty_declaration(SvParser::Property_declarationContext* ctx) override {
        exitAssertionScope(ctx);
    }

    void enterLet_declaration(SvParser::Let_declarationContext* ctx) override {
        enterAssertionScope(ParseRecordKind::Let,
                            ctx->let_identifier() ? ctx->let_identifier()->IDENTIFIER() : nullptr,
                            ctx);
    }
    void exitLet_declaration(SvParser::Let_declarationContext* ctx) override {
        exitAssertionScope(ctx);
    }

    // A formal argument (plan.md §6.49 S4, D3): a Port of its sequence,
    // property or let, as a function's. Its detail is the type as written
    // (`untyped` when none is; `local input int`), then the dimensions
    // and default after PARAM_DEFAULT_VALUE_SEP, as enterTf_port_item's.
    void pushAssertionFormal(antlr4::ParserRuleContext* item,
                             SvParser::Formal_port_identifierContext* fid,
                             antlr4::ParserRuleContext* type, antlr4::ParserRuleContext* dataType,
                             const std::string& local,
                             const std::vector<SvParser::Variable_dimensionContext*>& dims,
                             antlr4::ParserRuleContext* dflt) {
        if (!fid || m_assertionScopes.empty() || m_assertionScopes.back() < 0) return;
        if (dataType) recordTypeRef(static_cast<SvParser::Data_typeContext*>(dataType));
        std::string detail = type ? m_tokens->getText(type) : "untyped";
        if (!local.empty()) detail = local + " " + detail;
        std::string suffix;
        for (auto* d : dims) suffix += m_tokens->getText(d);
        if (dflt) suffix += " = " + m_tokens->getText(dflt);
        if (!suffix.empty()) detail += PARAM_DEFAULT_VALUE_SEP + suffix;
        pushId(ParseRecordKind::Port, fid->IDENTIFIER(), item, currentScope(), detail);
    }

    static bool hasLocalKeyword(antlr4::ParserRuleContext* ctx) {
        for (auto* child : ctx->children)
            if (auto* t = dynamic_cast<antlr4::tree::TerminalNode*>(child); t && t->getText() == "local")
                return true;
        return false;
    }

    void enterSequence_port_item(SvParser::Sequence_port_itemContext* ctx) override {
        std::string local;
        if (hasLocalKeyword(ctx)) {
            local = "local";
            if (auto* d = ctx->sequence_lvar_port_direction()) local += " " + d->getText();
        }
        auto* ft = ctx->sequence_formal_type();
        pushAssertionFormal(ctx, ctx->formal_port_identifier(), ft, ft ? ft->data_type() : nullptr,
                            local, ctx->variable_dimension(), ctx->sequence_actual_arg());
    }

    void enterProperty_port_item(SvParser::Property_port_itemContext* ctx) override {
        std::string local;
        if (hasLocalKeyword(ctx)) {
            local = "local";
            if (auto* d = ctx->property_lvar_port_direction()) local += " " + d->getText();
        }
        auto* ft = ctx->property_formal_type();
        auto* sft = ft ? ft->sequence_formal_type() : nullptr;
        pushAssertionFormal(ctx, ctx->formal_port_identifier(), ft, sft ? sft->data_type() : nullptr,
                            local, ctx->variable_dimension(), ctx->property_actual_arg());
    }

    void enterLet_port_item(SvParser::Let_port_itemContext* ctx) override {
        auto* ft = ctx->let_formal_type();
        pushAssertionFormal(ctx, ctx->formal_port_identifier(), ft, ft ? ft->data_type() : nullptr,
                            "", ctx->variable_dimension(), ctx->expression());
    }

    // A sequence's or property's local variable (plan.md §6.49 S4): a
    // Signal of its scope, as a data declaration's.
    void enterAssertion_variable_declaration(
        SvParser::Assertion_variable_declarationContext* ctx) override {
        if (m_assertionScopes.empty() || m_assertionScopes.back() < 0) return;
        auto* vdt = ctx->var_data_type();
        SvParser::Data_typeContext* dt = nullptr;
        if (vdt) {
            dt = vdt->data_type();
            if (!dt && vdt->data_type_or_implicit()) dt = vdt->data_type_or_implicit()->data_type();
        }
        recordTypeRef(dt);
        std::string type = dt ? dataTypeName(dt) : "";
        if (type.empty() && dt) type = m_tokens->getText(dt); // `int`, `bit [3:0]`
        auto* list = ctx->list_of_variable_decl_assignments();
        if (!list) return;
        for (auto* vda : list->variable_decl_assignment())
            if (auto* id = declaredVariable(vda))
                pushId(ParseRecordKind::Signal, id, vda, currentScope(), type);
    }

    void enterChecker_declaration(SvParser::Checker_declarationContext* ctx) override {
        if (!ctx->checker_identifier().empty())
            pushId(ParseRecordKind::Checker, ctx->checker_identifier(0)->IDENTIFIER(), ctx,
                   currentScope());
    }

    void enterGenvar_declaration(SvParser::Genvar_declarationContext* ctx) override {
        if (auto* list = ctx->list_of_genvar_identifiers())
            for (auto* gi : list->genvar_identifier())
                pushId(ParseRecordKind::Genvar, gi->IDENTIFIER(), ctx, currentScope());
    }

    void enterGenvar_initialization(SvParser::Genvar_initializationContext* ctx) override {
        // Only `for (genvar g = ...)` declares; `for (g = ...)` uses a genvar.
        if (ctx->children.empty() || ctx->children[0]->getText() != "genvar") return;
        if (auto* gi = ctx->genvar_identifier())
            pushId(ParseRecordKind::Genvar, gi->IDENTIFIER(), ctx, currentScope());
    }

    // ---- Block scopes (plan.md §6.30, "block scopes") ----
    // A begin/end or fork/join block is a scope when it is named or declares
    // something (LRM 9.3.5); a generate block's begin/end form always is
    // (27.5); a for/foreach loop that declares its own variables is a scope
    // around them and its body (12.7.1, 12.7.3). Each records a Block row
    // and pushes a frame; m_blockFrames remembers whether the enter pushed
    // one, so the exit pops exactly that.

    void enterSeq_block(SvParser::Seq_blockContext* ctx) override {
        auto ids = ctx->block_identifier();
        enterBlock(ctx, ids.empty() ? nullptr : ids[0]->IDENTIFIER(),
                   declaresSomething(ctx->block_item_declaration()));
    }
    void exitSeq_block(SvParser::Seq_blockContext*) override { exitBlock(); }

    void enterPar_block(SvParser::Par_blockContext* ctx) override {
        auto ids = ctx->block_identifier();
        enterBlock(ctx, ids.empty() ? nullptr : ids[0]->IDENTIFIER(),
                   declaresSomething(ctx->block_item_declaration()));
    }
    void exitPar_block(SvParser::Par_blockContext*) override { exitBlock(); }

    void enterGenerate_block(SvParser::Generate_blockContext* ctx) override {
        if (!hasToken(ctx, "begin")) {
            m_blockFrames.push_back(false); // a lone generate item: no begin/end
            return;
        }
        auto ids = ctx->generate_block_identifier();
        enterBlock(ctx, ids.empty() ? nullptr : ids[0]->IDENTIFIER(), true);
    }
    void exitGenerate_block(SvParser::Generate_blockContext*) override { exitBlock(); }

    // Instantiations inside these are `conditional` (plan.md §6.39 S3).
    void enterIf_generate_construct(SvParser::If_generate_constructContext*) override {
        ++m_conditionalGenerate;
    }
    void exitIf_generate_construct(SvParser::If_generate_constructContext*) override {
        --m_conditionalGenerate;
    }
    void enterCase_generate_construct(SvParser::Case_generate_constructContext*) override {
        ++m_conditionalGenerate;
    }
    void exitCase_generate_construct(SvParser::Case_generate_constructContext*) override {
        --m_conditionalGenerate;
    }

    void enterLoop_statement(SvParser::Loop_statementContext* ctx) override {
        bool declares = false;
        if (auto* init = ctx->for_initialization())
            declares = !init->for_variable_declaration().empty();
        else if (auto* lv = ctx->loop_variables())
            declares = !lv->index_variable_identifier().empty();
        enterBlock(ctx, nullptr, declares, /*namedOnly=*/false);
    }
    void exitLoop_statement(SvParser::Loop_statementContext*) override { exitBlock(); }

    // ---- Modports and clocking blocks (plan.md §6.30 leftovers) ----
    // Views of their enclosing interface or module: the row lists the names
    // it exposes ("<direction> <name>, ..." in `detail`), and the resolver
    // finds each in the enclosing scope, so a member is never a row of its
    // own (renaming `valid` renames `modport mp(input valid)` with it). An
    // unnamed clocking block has no name to reach it by and is skipped.

    void enterModport_item(SvParser::Modport_itemContext* ctx) override {
        std::vector<std::string> members;
        for (auto* decl : ctx->modport_ports_declaration()) {
            if (auto* simple = decl->modport_simple_ports_declaration()) {
                const std::string dir = simple->port_direction()->getText();
                for (auto* port : simple->modport_simple_port())
                    if (auto* id = port->port_identifier()) members.push_back(dir + " " + id->getText());
            } else if (auto* tf = decl->modport_tf_ports_declaration()) {
                const std::string dir = tf->import_export()->getText();
                for (auto* port : tf->modport_tf_port()) {
                    antlr4::ParserRuleContext* id = port->tf_identifier();
                    if (auto* proto = port->method_prototype()) {
                        if (auto* t = proto->task_prototype()) id = t->task_identifier();
                        else if (auto* f = proto->function_prototype()) id = f->function_identifier();
                    }
                    if (id) members.push_back(dir + " " + id->getText());
                }
            } else if (auto* clk = decl->modport_clocking_declaration()) {
                members.push_back("clocking " + clk->clocking_identifier()->getText());
            }
        }
        pushView(ParseRecordKind::Modport, ctx->modport_identifier()->IDENTIFIER(), ctx, members);
    }

    void enterClocking_declaration(SvParser::Clocking_declarationContext* ctx) override {
        const auto ids = ctx->clocking_identifier();
        if (ids.empty()) return;
        std::vector<std::string> members;
        for (auto* item : ctx->clocking_item()) {
            auto* dirCtx = item->clocking_direction();
            auto* assigns = item->list_of_clocking_decl_assign();
            if (!dirCtx || !assigns) continue;
            const bool in = hasToken(dirCtx, "input"), out = hasToken(dirCtx, "output");
            const std::string dir = in && out ? "inout" : in ? "input" : out ? "output" : "inout";
            for (auto* a : assigns->clocking_decl_assign())
                members.push_back(dir + " " + a->signal_identifier()->getText());
        }
        pushView(ParseRecordKind::Clocking, ids[0]->IDENTIFIER(), ctx, members);
    }

    void pushView(ParseRecordKind kind, antlr4::tree::TerminalNode* id,
                  antlr4::ParserRuleContext* ctx, const std::vector<std::string>& members) {
        std::string detail;
        for (const auto& m : members) detail += (detail.empty() ? "" : ", ") + m;
        const size_t before = m_records.size();
        pushId(kind, id, ctx, currentScope(), detail);
        if (m_records.size() == before) return;
        const EndPos end = translatedEnd(ctx->stop);
        m_records.back().endLine = end.line;
        m_records.back().endCol  = end.col;
    }

    void enterFor_variable_declaration(SvParser::For_variable_declarationContext* ctx) override {
        recordTypeRef(ctx->data_type());
        const std::string type = dataTypeName(ctx->data_type());
        for (auto* vi : ctx->variable_identifier())
            pushId(ParseRecordKind::Signal, vi->IDENTIFIER(), ctx, currentScope(), type);
    }

    void enterLoop_variables(SvParser::Loop_variablesContext* ctx) override {
        for (auto* ivi : ctx->index_variable_identifier())
            pushId(ParseRecordKind::Signal, ivi->IDENTIFIER(), nullptr, currentScope());
    }

    // ---- Package imports / exports ----

    void enterPackage_export_declaration(
        SvParser::Package_export_declarationContext* ctx) override {
        m_inExport = true;
        // `export *::*` has no package_import_item: recorded as package "*"
        // (plan.md §6.37), so the import check knows the package exports
        // whatever it imports.
        if (ctx->package_import_item().empty()) {
            auto* tok = ctx->getStart();
            const int compiledLine = static_cast<int>(tok->getLine());
            auto [file, line] = translateLine(compiledLine, m_sourceMap);
            const int col = translateColumn(compiledLine,
                                            static_cast<int>(tok->getCharPositionInLine()),
                                            m_sourceMap);
            m_imports.push_back({"*", "*", line, file, true, currentScopeChain(), col, col});
        }
    }

    void exitPackage_export_declaration(
        SvParser::Package_export_declarationContext* /*ctx*/) override {
        m_inExport = false;
    }

    void enterPackage_import_item(SvParser::Package_import_itemContext* ctx) override {
        auto* pkgCtx = ctx->package_identifier();
        if (!pkgCtx) return;
        auto* pkgId = pkgCtx->IDENTIFIER();
        if (!pkgId) return;
        std::string pkg  = pkgId->getText();
        std::string item = ctx->IDENTIFIER() ? ctx->IDENTIFIER()->getText() : "*";
        auto* tok = pkgId->getSymbol();
        const int compiledLine = static_cast<int>(tok->getLine());
        auto [file, line] = translateLine(compiledLine, m_sourceMap);
        auto columnOf = [&](antlr4::Token* t) {
            return translateColumn(static_cast<int>(t->getLine()),
                                   static_cast<int>(t->getCharPositionInLine()), m_sourceMap);
        };
        const int pkgCol = columnOf(tok);
        const int itemCol = ctx->IDENTIFIER() ? columnOf(ctx->IDENTIFIER()->getSymbol()) : pkgCol;
        m_imports.push_back({pkg, item, line, file, m_inExport, currentScopeChain(), itemCol, pkgCol});
    }

    // ---- Instantiations (module/interface/program references) ----

    void enterModule_instantiation(SvParser::Module_instantiationContext* ctx) override {
        recordInstantiations(ctx->module_identifier()->IDENTIFIER(), ctx->hierarchical_instance());
    }

    void enterInterface_instantiation(SvParser::Interface_instantiationContext* ctx) override {
        recordInstantiations(ctx->interface_identifier()->IDENTIFIER(), ctx->hierarchical_instance());
    }

    void enterProgram_instantiation(SvParser::Program_instantiationContext* ctx) override {
        recordInstantiations(ctx->program_identifier()->IDENTIFIER(), ctx->hierarchical_instance());
    }

    // ---- Function/task calls (plan.md §6.23) ----
    // tf_call: ps_or_hierarchical_tf_identifier attribute_instance*
    //          '(' list_of_arguments ')'
    // paren_less_tf_call: the same without the parens, a call statement
    // (`initial t;`) -- zero argument slots.
    // Both are bare calls only: `f(`, `pkg::f(`, `Class::f(` (the grammar
    // parses a dotted call `obj.method(` as a primary name with call parens,
    // plan.md §6.33 C2), matching §6.22 follow-up's own signature-help
    // scope limit -- a dotted call needs completion's own chain-resolution
    // machinery, not this check.
    void enterTf_call(SvParser::Tf_callContext* ctx) override {
        recordCall(ctx->ps_or_hierarchical_tf_identifier(), ctx->list_of_arguments());
    }

    void enterParen_less_tf_call(SvParser::Paren_less_tf_callContext* ctx) override {
        recordCall(ctx->ps_or_hierarchical_tf_identifier(), nullptr);
    }

    // idCtx: the callee name as written (a ps_or_hierarchical_tf_identifier,
    // or a misparsed block declaration's variable_identifier).
    void recordCall(antlr4::ParserRuleContext* idCtx, SvParser::List_of_argumentsContext* args) {
        if (!idCtx) return;
        const std::string idText = m_tokens->getText(idCtx);

        // The callee's own bare name is always the last token of this
        // subtree regardless of alternative matched -- a "pkg::"/"Class::"
        // prefix, if present, always precedes it, never splits it.
        std::string name = idCtx->getStop()->getText();
        std::string scope = extractCalleeScope(idText);

        auto* tok = idCtx->getStart();
        int compiledLine = static_cast<int>(tok->getLine());
        int compiledCol  = static_cast<int>(tok->getCharPositionInLine());
        auto [file, line] = translateLine(compiledLine, m_sourceMap);
        int col = translateColumn(compiledLine, compiledCol, m_sourceMap);

        auto* nameTok = idCtx->getStop();
        int compiledNameLine = static_cast<int>(nameTok->getLine());
        int nameLine = translateLine(compiledNameLine, m_sourceMap).second;
        int nameCol  = translateColumn(compiledNameLine,
                                       static_cast<int>(nameTok->getCharPositionInLine()),
                                       m_sourceMap);

        m_calls.push_back({std::move(name), std::move(scope),
                            extractArgSlots(args), line, col, file,
                            nameLine, nameCol});
    }

    // ---- Type references (plan.md §6.21 step 2) ----
    // Recorded only at declaration sites, once per written type: the
    // grammar also reads a plain identifier as a data_type inside
    // expressions (`$bits(sig)`, `#(.W(N))`, `arr[SIZE]`), so a listener on
    // every data_type would record names that aren't types.

    void recordTypeRef(antlr4::tree::TerminalNode* id, std::string qualifier) {
        if (!id) return;
        auto* tok = id->getSymbol();
        const int compiledLine = static_cast<int>(tok->getLine());
        auto [file, line] = translateLine(compiledLine, m_sourceMap);
        const int col = translateColumn(compiledLine,
                                        static_cast<int>(tok->getCharPositionInLine()),
                                        m_sourceMap);
        m_typeRefs.push_back({id->getText(), std::move(qualifier), line, col, file});
    }

    // The user type a data_type names, if any: `[pkg::|C::]T`, a class type
    // `[pkg::]C[#(...)][::Nested...]` (the last segment, qualified by the
    // rest), or a virtual interface's interface. Built-in, inline
    // struct/union/enum and `type(...)` types name none.
    void recordTypeRef(SvParser::Data_typeContext* dt) {
        if (!dt) return;
        if (auto* ti = dt->type_identifier()) {
            recordTypeRef(ti->IDENTIFIER(), dt->class_scope() ? classScopeName(dt->class_scope())
                                                              : packageScopeName(dt->package_scope()));
        } else if (auto* ct = dt->class_type()) {
            recordTypeRef(ct);
        } else if (auto* ii = dt->interface_identifier()) {
            recordTypeRef(ii->IDENTIFIER(), "");
        }
    }

    void recordTypeRef(SvParser::Class_typeContext* ct) {
        if (!ct) return;
        auto* psci = ct->ps_class_identifier();
        if (!psci || !psci->class_identifier()) return;
        std::string qualifier = packageScopeName(psci->package_scope());
        auto* last = psci->class_identifier();
        for (auto* nested : ct->class_identifier()) {
            if (last->IDENTIFIER())
                qualifier += (qualifier.empty() ? "" : "::") + last->IDENTIFIER()->getText();
            last = nested;
        }
        recordTypeRef(last->IDENTIFIER(), std::move(qualifier));
    }

    void recordTypeRef(SvParser::Ps_class_identifierContext* psci) {
        if (!psci || !psci->class_identifier()) return;
        recordTypeRef(psci->class_identifier()->IDENTIFIER(),
                      packageScopeName(psci->package_scope()));
    }

    // ---- Types inside `#(...)` and casts (plan.md §6.48 S2) ----
    // A bare name there may be a value (`#(W)`, `N'(x)`): recorded with
    // maybeValue, checked as naming anything. Only a class type with its
    // own `#(...)` or a virtual interface is a type for certain.

    // Tokens [first, last] (default channel) spelling `[$unit::|q::...]name`
    // and nothing else: the name's token and the qualifier, else nullptr.
    std::pair<antlr4::Token*, std::string> plainName(size_t first, size_t last) const {
        std::vector<antlr4::Token*> toks;
        for (size_t i = first; i <= last && i < m_tokens->size(); ++i) {
            auto* t = m_tokens->get(i);
            if (t->getChannel() == antlr4::Token::DEFAULT_CHANNEL) toks.push_back(t);
        }
        if (toks.empty() || toks.size() % 2 == 0) return {nullptr, ""};
        std::string qualifier;
        for (size_t i = 0; i < toks.size(); ++i) {
            const bool isName = toks[i]->getType() == SvParser::IDENTIFIER ||
                                (i == 0 && toks.size() > 1 && toks[i]->getText() == "$unit");
            if (i % 2 == 0 ? !isName : toks[i]->getText() != "::") return {nullptr, ""};
            if (i % 2 == 0 && i + 1 < toks.size())
                qualifier += (qualifier.empty() ? "" : "::") + toks[i]->getText();
        }
        return {toks.back(), qualifier};
    }

    void recordValueOrTypeRef(antlr4::ParserRuleContext* ctx) {
        if (!ctx || !ctx->getStart() || !ctx->getStop()) return;
        recordValueOrTypeRef(ctx->getStart()->getTokenIndex(), ctx->getStop()->getTokenIndex());
    }

    void recordValueOrTypeRef(size_t first, size_t last) {
        auto [tok, qualifier] = plainName(first, last);
        if (!tok) return;
        const int compiledLine = static_cast<int>(tok->getLine());
        auto [file, line] = translateLine(compiledLine, m_sourceMap);
        const int col = translateColumn(compiledLine,
                                        static_cast<int>(tok->getCharPositionInLine()),
                                        m_sourceMap);
        m_typeRefs.push_back({tok->getText(), std::move(qualifier), line, col, file, true});
    }

    // Each actual of a `#(...)`, wherever it is written (declarations,
    // instantiations, `C #(X)::` in expressions); a nested one has its own.
    void enterParameter_value_assignment(SvParser::Parameter_value_assignmentContext* ctx) override {
        auto* list = ctx->list_of_parameter_assignments();
        if (!list) return;
        for (auto* o : list->ordered_parameter_assignment()) recordTypeArg(o->param_expression());
        for (auto* n : list->named_parameter_assignment()) recordTypeArg(n->param_expression());
    }

    void recordTypeArg(SvParser::Param_expressionContext* pe) {
        if (!pe) return;
        if (auto* dt = pe->data_type()) {
            auto* ct = dt->class_type();
            if ((ct && !ct->parameter_value_assignment().empty()) || dt->interface_identifier()) {
                recordTypeRef(dt); // a type for certain
                return;
            }
            if (ct || dt->type_identifier()) recordValueOrTypeRef(dt);
            return;
        }
        recordValueOrTypeRef(pe->mintypmax_expression());
    }

    // `T'(x)` / `N'(x)` in an expression: a plain scoped name, then the cast.
    void enterCast_tail(SvParser::Cast_tailContext* ctx) override {
        auto* tail = dynamic_cast<antlr4::ParserRuleContext*>(ctx->parent);
        if (!dynamic_cast<SvParser::Plain_name_tailContext*>(tail) &&
            !dynamic_cast<SvParser::Name_tailContext*>(tail))
            return;
        auto* sn = dynamic_cast<SvParser::Scoped_nameContext*>(tail->parent);
        if (!sn || sn->dotted_identifier()) return;
        auto* primary = dynamic_cast<SvParser::PrimaryContext*>(sn->parent);
        auto* from = primary ? static_cast<antlr4::ParserRuleContext*>(primary) : sn;
        const size_t tailStart = tail->getStart()->getTokenIndex();
        if (tailStart == 0) return;
        recordValueOrTypeRef(from->getStart()->getTokenIndex(), tailStart - 1);
    }

    // The same in a constant expression: `T'(x)` (simple_type) or
    // `N'(x)` (a constant_primary that is a plain name).
    void enterConstant_primary(SvParser::Constant_primaryContext* ctx) override {
        if (!ctx->SINGLE_QUOTE()) return;
        if (auto* st = ctx->simple_type()) {
            recordValueOrTypeRef(st);
        } else if (auto* inner = ctx->constant_primary()) {
            recordValueOrTypeRef(inner);
        }
    }

    // ---- Parameters ----

    void enterParameter_declaration(SvParser::Parameter_declarationContext* ctx) override {
        if (auto* dtoi = ctx->data_type_or_implicit()) recordTypeRef(dtoi->data_type());
        extractParams(ctx->list_of_param_assignments(), userTypeName(ctx->data_type_or_implicit()));
        extractTypeParams(ctx->list_of_type_assignments());
    }

    void enterLocal_parameter_declaration(
        SvParser::Local_parameter_declarationContext* ctx) override {
        if (auto* dtoi = ctx->data_type_or_implicit()) recordTypeRef(dtoi->data_type());
        extractParams(ctx->list_of_param_assignments(), userTypeName(ctx->data_type_or_implicit()));
        extractTypeParams(ctx->list_of_type_assignments());
    }

    // A parameter port without the `parameter`/`localparam` keyword:
    // `#(int W = 8)`, `#(type T = int)` (the keyword forms go through the
    // two listeners above), and `#(W = 8, ...)`'s leading assignments.
    void enterParameter_port_declaration(
        SvParser::Parameter_port_declarationContext* ctx) override {
        recordTypeRef(ctx->data_type());
        extractParams(ctx->list_of_param_assignments(), dataTypeName(ctx->data_type()));
        extractTypeParams(ctx->list_of_type_assignments());
    }

    void enterParameter_port_list(SvParser::Parameter_port_listContext* ctx) override {
        extractParams(ctx->list_of_param_assignments());
    }

private:
    const std::vector<SourceLine>& m_sourceMap;
    antlr4::CommonTokenStream* m_tokens;
    bool                      m_collectDocs;
    std::vector<ParseRecord>  m_records;
    std::vector<ImportRecord> m_imports;
    std::vector<InstantiationRecord> m_instantiations;
    int m_conditionalGenerate{0}; // depth of if / case generate constructs
    std::vector<CallRecord>   m_calls;
    std::vector<TypeRefRecord> m_typeRefs;
    std::unordered_map<std::string, std::string> m_includeScopes;
    std::string               m_lastRuleFile; // file of the last rule entered
    int                       m_lastTokenLine{0};  // output line of the last token visited
    std::vector<std::string>  m_lastTokenScopes;   // the scope stack at it
    std::vector<std::string>  m_scopeStack;
    // Each open sequence/property/let: its record's index, -1 when unnamed
    // (plan.md §6.49 S4).
    std::vector<int>          m_assertionScopes;
    std::vector<bool>         m_blockFrames; // per open block/loop: pushed a scope?
    bool                      m_inExport{false};
    std::string               m_itemAccess;      // current class item's access ("" outside one)
    std::string               m_itemAccessScope; // the class scope chain it applies in
    bool                      m_itemStatic = false; // current class item is `static`
    bool                      m_itemRand = false;   // current class item is `rand`/`randc`
    // The covergroup being walked (plan.md §6.72): its rows' scope, the
    // level an option is set at, and the options set so far per coverpoint
    // / cross (nullptr: the covergroup itself).
    struct CovergroupState {
        bool        inside = false;
        std::string scope;
        uint8_t     level = COV_COVERGROUP;
        antlr4::ParserRuleContext* target = nullptr;
        std::map<std::tuple<antlr4::ParserRuleContext*, bool, std::string>, int> set;
    };
    std::vector<BindRecord>   m_binds;      // plan.md §6.74 S1
    std::string               m_bindTarget; // inside `bind <module> ...`: the module
    CovergroupState           m_cov;
    std::vector<ParseError>   m_coverageErrors; // the walker's checks (coverage, return)
    // The subroutine (or randsequence) each open `return` belongs to
    // (plan.md §6.73 S3).
    enum class ReturnFrame { Function, VoidFunction, Constructor, Task, Randsequence };
    std::vector<ReturnFrame>  m_returnFrames;

    // One tf_port_item's name, direction and type after LRM 13.3's
    // inheritance rules. A default-constructed TfPort stands for "no
    // previous argument".
    struct TfPort {
        antlr4::tree::TerminalNode* name{nullptr};
        std::string dir{"input"};
        std::string type;
        bool isFirst{true};
        // The item's own written type, when it is the type (not inherited,
        // and not a bare identifier taken as the argument's name).
        SvParser::Data_typeContext* ownType{nullptr};
        // The type's `#(...)` actuals as ParseRecord::typeArgs, inherited
        // with the type (`C #(x) a, b`; plan.md §6.45 S4).
        std::string typeArgs;
    };

    // `item` resolved against the argument before it: a missing direction is
    // inherited; a missing type is `logic` on the first argument or after an
    // explicit direction, else inherited. A bare-identifier "type" with no
    // port_identifier is the argument's name -- always in a body (names are
    // mandatory there), and in a prototype only when the previous argument
    // was named (`f(int, my_t)` keeps `my_t` as an unnamed argument's type).
    TfPort effectiveTfPort(SvParser::Tf_port_itemContext* item, const TfPort& prev,
                           SvParser::Tf_port_listContext* list) const {
        TfPort p;
        p.isFirst = false;
        auto* dtoi = item->data_type_or_implicit();
        std::string typeText = dtoi ? m_tokens->getText(dtoi) : "";
        if (auto* pid = item->port_identifier()) {
            p.name = pid->IDENTIFIER();
        } else if (auto* bare = bareTypeIdentifier(dtoi)) {
            const bool prototype =
                dynamic_cast<SvParser::Function_prototypeContext*>(list->parent) ||
                dynamic_cast<SvParser::Task_prototypeContext*>(list->parent) ||
                dynamic_cast<SvParser::Class_constructor_prototypeContext*>(list->parent);
            if (!prototype || prev.name) {
                p.name = bare;
                typeText.clear();
            }
        }
        auto* tpd = item->tf_port_direction();
        p.dir = tpd ? m_tokens->getText(tpd) : prev.dir;
        if (!typeText.empty()) p.ownType = dtoi->data_type();
        if (!typeText.empty())            p.type = typeText;
        else if (prev.isFirst || tpd)     p.type = "logic";
        else                              p.type = prev.type;
        if (p.ownType)                    p.typeArgs = dataTypeArgs(p.ownType);
        else if (typeText.empty() && !prev.isFirst && !tpd) p.typeArgs = prev.typeArgs;
        return p;
    }

    // A scope's end: its stop token's line and the column just past it,
    // translated through the source map; {0, 0} if the token is null.
    // The last token of a subroutine body: the rule's stop token, or -- when
    // a syntax error ended the rule early, as a half-typed line does
    // (`occ` alone before `endfunction`) -- the body's own end keyword
    // further on, so that line stays inside the body's scope (completion
    // there needs the body's locals and, out of class, its class). Never
    // past the start of another subroutine.
    antlr4::Token* bodyStop(antlr4::ParserRuleContext* ctx, const std::string& endKeyword) const {
        antlr4::Token* stop = ctx->stop;
        if (!ctx->exception || !stop || stop->getText() == endKeyword) return stop;
        for (size_t i = stop->getTokenIndex() + 1; i < m_tokens->size(); ++i) {
            antlr4::Token* t = m_tokens->get(i);
            if (t->getType() == antlr4::Token::EOF) break;
            if (t->getChannel() != antlr4::Token::DEFAULT_CHANNEL) continue;
            const std::string text = t->getText();
            if (text == endKeyword) return t;
            if (text == "function" || text == "task") break;
        }
        return stop;
    }

    EndPos translatedEnd(antlr4::Token* stop) const {
        if (!stop) return {};
        const int compiledLine = static_cast<int>(stop->getLine());
        auto [f, line] = translateLine(compiledLine, m_sourceMap);
        const int col = translateColumn(compiledLine,
                                        static_cast<int>(stop->getCharPositionInLine()),
                                        m_sourceMap);
        return {line, col + static_cast<int>(stop->getText().size())};
    }

    // Push using the identifier token's position (more precise than the rule start).
    // ---- Specializations (plan.md §6.44 S6) ----
    // A `#(...)`'s actuals as ParseRecord::typeArgs: each one's source text
    // (whitespace collapsed), `\x1F`-joined; a named one as `.N(text)`.
    std::string argText(antlr4::ParserRuleContext* ctx) const {
        std::string out;
        bool space = false;
        for (char c : m_tokens->getText(ctx)) {
            if (std::isspace(static_cast<unsigned char>(c))) { space = !out.empty(); continue; }
            if (space) out += ' ';
            space = false;
            out += c;
        }
        return out;
    }
    std::string parameterValueArgs(SvParser::Parameter_value_assignmentContext* pva) const {
        auto* list = pva ? pva->list_of_parameter_assignments() : nullptr;
        if (!list) return "";
        std::vector<std::string> items;
        for (auto* o : list->ordered_parameter_assignment())
            items.push_back(o->param_expression() ? argText(o->param_expression()) : "");
        for (auto* n : list->named_parameter_assignment())
            items.push_back("." + (n->parameter_identifier() ? n->parameter_identifier()->getText()
                                                             : std::string{}) +
                            "(" + (n->param_expression() ? argText(n->param_expression()) : "") +
                            ")");
        std::string out;
        for (size_t i = 0; i < items.size(); ++i) {
            if (i) out += '\x1F';
            out += items[i];
        }
        return out;
    }
    // The actuals of a class_type's last class name (`C #(x)`, `p::C #(x)`,
    // `A #(y)::C #(x)` -> x).
    std::string classTypeArgs(SvParser::Class_typeContext* ct) const {
        if (!ct) return "";
        SvParser::Parameter_value_assignmentContext* last = nullptr;
        for (auto* child : ct->children) {
            if (dynamic_cast<SvParser::Class_identifierContext*>(child) ||
                dynamic_cast<SvParser::Ps_class_identifierContext*>(child))
                last = nullptr;
            else if (auto* pva = dynamic_cast<SvParser::Parameter_value_assignmentContext*>(child))
                last = pva;
        }
        return parameterValueArgs(last);
    }
    std::string dataTypeArgs(SvParser::Data_typeContext* dt) const {
        return dt ? classTypeArgs(dt->class_type()) : "";
    }
    // A class's parameter port list's names in order, value and type
    // parameters alike (positional actuals count both), `\x1F`-joined.
    static std::string formalParameterNames(SvParser::Parameter_port_listContext* ppl) {
        if (!ppl) return "";
        std::string out;
        bool first = true;
        std::function<void(antlr4::tree::ParseTree*)> walk = [&](antlr4::tree::ParseTree* t) {
            std::string name;
            if (auto* pa = dynamic_cast<SvParser::Param_assignmentContext*>(t)) {
                if (pa->parameter_identifier()) name = pa->parameter_identifier()->getText();
            } else if (auto* ta = dynamic_cast<SvParser::Type_assignmentContext*>(t)) {
                if (ta->type_identifier()) name = ta->type_identifier()->getText();
            } else {
                for (auto* c : t->children) walk(c);
                return;
            }
            if (!first) out += '\x1F';
            out += name;
            first = false;
        };
        walk(ppl);
        return out;
    }
    // Sets the record pushed since `before` (if any) to carry `args`.
    void setTypeArgs(size_t before, const std::string& args) {
        if (m_records.size() > before) m_records[before].typeArgs = args;
    }

    void pushId(ParseRecordKind kind, antlr4::tree::TerminalNode* id,
                antlr4::ParserRuleContext* ctx,
                const std::string& parent = "", const std::string& detail = "") {
        if (!id) return;
        pushIdInScope(kind, id, ctx, currentScopeChain(), parent, detail);
        // Push this record's name onto the scope stack so nested declarations
        // have it as their parent. Only top-level named scopes push here.
        if (kind == ParseRecordKind::Module   ||
            kind == ParseRecordKind::Interface ||
            kind == ParseRecordKind::Package   ||
            kind == ParseRecordKind::Class     ||
            kind == ParseRecordKind::Function  ||
            kind == ParseRecordKind::Task      ||
            kind == ParseRecordKind::Program) {
            pushScope(id->getText());
        }
    }

    // An out-of-class method body, `function/task C::m(...)` (plan.md §6.30
    // step D): the row is recorded in the class's own scope (next to the
    // extern prototype) and the body's scope frame is "C::m", so its locals
    // and arguments nest under `<class scope>::m` and the class's members are
    // on their lexical scope chain. The written qualifier is taken relative to
    // the current scope chain (`Outer::Inner` inside package p is
    // p::Outer::Inner); leading segments that restate the enclosing frames
    // are dropped (`p::C` written inside package p is p::C).
    void pushOutOfClassBody(ParseRecordKind kind, antlr4::tree::TerminalNode* id,
                            antlr4::ParserRuleContext* ctx, SvParser::Class_scopeContext* cs,
                            const std::string& detail = "") {
        if (!id) return;
        std::vector<std::string> segs;
        const std::string written = classScopeName(cs);
        for (size_t start = 0;;) {
            size_t sep = written.find("::", start);
            segs.push_back(written.substr(start, sep == std::string::npos ? std::string::npos
                                                                          : sep - start));
            if (sep == std::string::npos) break;
            start = sep + 2;
        }
        if (segs.empty() || segs.back().empty()) {
            pushId(kind, id, ctx, currentScope(), detail);
            return;
        }
        // Drop leading qualifier segments that restate the enclosing frames.
        size_t skip = 0;
        while (skip < m_scopeStack.size() && skip + 1 < segs.size() &&
               segs[skip] == m_scopeStack[skip])
            ++skip;
        std::string rel;
        for (size_t i = skip; i < segs.size(); ++i) rel += (rel.empty() ? "" : "::") + segs[i];

        const std::string chain      = currentScopeChain();
        const std::string classScope = chain.empty() ? rel : chain + "::" + rel;
        pushIdInScope(kind, id, ctx, classScope, segs.back(), detail);
        pushScope(rel + "::" + id->getText());
    }

    // The class item's access: its `local` / `protected` qualifier, written
    // directly or inside a property_qualifier / method_qualifier; and
    // whether it is `static` (plan.md §6.44 S2). A property's `static` may
    // also parse as its data_declaration's lifetime (`const static int x;`),
    // which for a class property means the same. A method's own lifetime
    // (`function static int f`) is the lifetime of its variables, not a
    // class-static method, and doesn't count.
    void beginClassItem(antlr4::ParserRuleContext* ctx) {
        m_itemAccess.clear();
        m_itemStatic = false;
        m_itemRand = false;
        m_itemAccessScope = currentScopeChain();
        for (auto* child : ctx->children) {
            auto* q = dynamic_cast<SvParser::Class_item_qualifierContext*>(child);
            if (auto* pq = dynamic_cast<SvParser::Property_qualifierContext*>(child)) {
                if (pq->random_qualifier()) m_itemRand = true;
                q = pq->class_item_qualifier();
            }
            else if (auto* mq = dynamic_cast<SvParser::Method_qualifierContext*>(child))
                q = mq->class_item_qualifier();
            if (!q) continue;
            if (const std::string text = q->getText(); text == "local" || text == "protected")
                m_itemAccess = text;
            else if (text == "static")
                m_itemStatic = true;
        }
        if (auto* prop = dynamic_cast<SvParser::Class_propertyContext*>(ctx))
            if (auto* dd = prop->data_declaration(); dd && dd->lifetime() &&
                                                    dd->lifetime()->getText() == "static")
                m_itemStatic = true;
    }
    void endClassItem() {
        m_itemAccess.clear();
        m_itemStatic = false;
        m_itemRand = false;
    }

    // A block is a scope if `isScope`, or if it is named (`label`) unless
    // `namedOnly` is false (a loop has no label). Its row is named by the
    // label, else "@<line>.<col>" of the block's first token (begin, fork,
    // for, foreach), and spans the whole block.
    void enterBlock(antlr4::ParserRuleContext* ctx, antlr4::tree::TerminalNode* label,
                    bool isScope, bool namedOnly = true) {
        if (!isScope && !(namedOnly && label)) {
            m_blockFrames.push_back(false);
            return;
        }
        auto* tok = label ? label->getSymbol() : ctx->getStart();
        int compiledLine = static_cast<int>(tok->getLine());
        int compiledCol  = static_cast<int>(tok->getCharPositionInLine());
        auto [file, line] = translateLine(compiledLine, m_sourceMap);
        int col = translateColumn(compiledLine, compiledCol, m_sourceMap);
        const std::string name =
            label ? label->getText() : "@" + std::to_string(line) + "." + std::to_string(col);
        const EndPos end = translatedEnd(ctx->stop);
        ParseRecord rec{ParseRecordKind::Block, name, line, col, currentScope(), "",
                        end.line, currentScopeChain(), file};
        rec.endCol = end.col;
        m_records.push_back(std::move(rec));
        pushScope(name);
        m_blockFrames.push_back(true);
    }

    void exitBlock() {
        if (m_blockFrames.empty()) return;
        if (m_blockFrames.back()) popScope();
        m_blockFrames.pop_back();
    }

    // A block's declarations declare something unless each is a leading
    // assignment the grammar read as a declaration (`x = 1;`).
    static bool declaresSomething(
        const std::vector<SvParser::Block_item_declarationContext*>& items) {
        for (auto* item : items) {
            auto* dd = item->data_declaration();
            if (!dd || !isMisparsedAssignment(dd)) return true;
        }
        return false;
    }

    static bool hasToken(antlr4::ParserRuleContext* ctx, const std::string& text) {
        for (auto* child : ctx->children)
            if (auto* t = dynamic_cast<antlr4::tree::TerminalNode*>(child); t && t->getText() == text)
                return true;
        return false;
    }

    static std::string lastScopeSegment(const std::string& frame) {
        auto sep = frame.rfind("::");
        return sep == std::string::npos ? frame : frame.substr(sep + 2);
    }

    // Records `id` with an explicit `scope` instead of the scope stack's
    // chain (struct members live in a scope named after their owner, which
    // is never on the stack). Never pushes a scope. `ctx` is the declaration
    // the doc comment is looked up around (null: no doc).
    void pushIdInScope(ParseRecordKind kind, antlr4::tree::TerminalNode* id,
                       antlr4::ParserRuleContext* ctx, const std::string& scope,
                       const std::string& parent = "", const std::string& detail = "") {
        if (!id) return;
        auto* tok = id->getSymbol();
        int compiledLine = static_cast<int>(tok->getLine());
        int compiledCol  = static_cast<int>(tok->getCharPositionInLine());
        auto [file, line] = translateLine(compiledLine, m_sourceMap);
        int col = translateColumn(compiledLine, compiledCol, m_sourceMap);
        const bool inItem = scope == m_itemAccessScope;
        m_records.push_back({kind, id->getText(), line, col, parent, detail, 0, scope, file,
                             ctx && m_collectDocs ? docFor(ctx) : std::string{},
                             inItem ? m_itemAccess : std::string{}});
        m_records.back().isStatic = inItem && m_itemStatic;
        m_records.back().isRand   = inItem && m_itemRand;
    }

    // An Error over `len` characters at `tok`, the `coverage` check's.
    void coverageError(antlr4::Token* tok, size_t len, std::string message) {
        walkerCheckError(tok, len, std::move(message), "coverage");
    }
    // An Error of the walker's check `code` (coverage, return).
    void walkerCheckError(antlr4::Token* tok, size_t len, std::string message,
                          const char* code) {
        const int compiledLine = static_cast<int>(tok->getLine());
        auto [file, line] = translateLine(compiledLine, m_sourceMap);
        const int col = translateColumn(compiledLine,
                                        static_cast<int>(tok->getCharPositionInLine()),
                                        m_sourceMap);
        ParseError e{line, col, std::move(message), file, 1, col + static_cast<int>(len)};
        e.code = code;
        m_coverageErrors.push_back(std::move(e));
    }

    // ---- Doc comments (plan.md §6.31) ----

    static bool isComment(const antlr4::Token* t) {
        return t->getType() == SvLexer::ONE_LINE_COMMENT || t->getType() == SvLexer::BLOCK_COMMENT;
    }

    // Compiled line a comment ends on (a line comment's token carries its
    // newline, so that is its own line).
    static int lastLineOf(const antlr4::Token* t) {
        int line = static_cast<int>(t->getLine());
        if (t->getType() == SvLexer::BLOCK_COMMENT) {
            const std::string text = t->getText();
            line += static_cast<int>(std::count(text.begin(), text.end(), '\n'));
        }
        return line;
    }

    // A token that ends the previous construct: the declaration starts after it.
    static bool endsConstruct(const std::string& text) {
        static const char* const kEnds[] = {";", ",", "(", ")", "{", "}", "begin", "fork",
                                            "join", "join_any", "join_none"};
        for (const char* e : kEnds)
            if (text == e) return true;
        return text.rfind("end", 0) == 0; // end, endfunction, endclass, ...
    }

    // The declaration's first token: ctx's start moved left over the
    // qualifiers written before it on the same line (`pure virtual`,
    // `protected`, `extern`, `rand`, a variable's type, ...).
    antlr4::Token* declarationAnchor(antlr4::ParserRuleContext* ctx) const {
        antlr4::Token* anchor = ctx->getStart();
        const size_t line = anchor->getLine();
        for (size_t i = anchor->getTokenIndex(); i-- > 0;) {
            antlr4::Token* t = m_tokens->get(i);
            if (t->getChannel() != antlr4::Token::DEFAULT_CHANNEL) continue;
            if (t->getLine() != line || endsConstruct(t->getText())) break;
            anchor = t;
        }
        return anchor;
    }

    // True when only whitespace precedes token `i` on its line.
    bool startsLine(size_t i) const {
        while (i-- > 0) {
            antlr4::Token* t = m_tokens->get(i);
            if (t->getType() == SvLexer::ONE_LINE_COMMENT) return true;
            if (t->getType() != SvLexer::WHITE_SPACE) return false;
            if (t->getText().find('\n') != std::string::npos) return true;
        }
        return true;
    }

    // The comment block ending on the line directly above `anchor`: comments
    // that each start their line, on consecutive lines of the anchor's own
    // file. Consecutive in both the compiled output and the original file,
    // so a blank line, a directive, an inactive `ifdef or an `include
    // boundary between them breaks the block.
    std::string docAbove(const antlr4::Token* anchor) const {
        const int anchorLine = static_cast<int>(anchor->getLine());
        const auto [file, origLine] = translateLine(anchorLine, m_sourceMap);
        auto inPlace = [&](int l) {
            auto [f, o] = translateLine(l, m_sourceMap);
            return f == file && o == origLine - (anchorLine - l);
        };
        std::vector<std::string> comments;
        int expected = anchorLine - 1;
        for (size_t i = anchor->getTokenIndex(); i-- > 0;) {
            antlr4::Token* t = m_tokens->get(i);
            if (t->getChannel() == antlr4::Token::DEFAULT_CHANNEL) break;
            if (!isComment(t)) continue;
            if (lastLineOf(t) != expected || !startsLine(i)) break;
            bool contiguous = true;
            for (int l = static_cast<int>(t->getLine()); l <= expected && contiguous; ++l)
                contiguous = inPlace(l);
            if (!contiguous) break;
            comments.push_back(t->getText());
            expected = static_cast<int>(t->getLine()) - 1;
        }
        std::reverse(comments.begin(), comments.end());
        return cleanDocComment(comments);
    }

    // A comment following a one-line declaration on its line, after at most
    // one `,`/`;` (`int count; // items`, `input clk, // clock`).
    std::string docAfter(const antlr4::Token* anchor, antlr4::ParserRuleContext* ctx) const {
        const antlr4::Token* stop = ctx->getStop();
        if (!stop || stop->getLine() != anchor->getLine()) return "";
        bool separated = false;
        for (size_t i = stop->getTokenIndex() + 1; i < m_tokens->size(); ++i) {
            antlr4::Token* t = m_tokens->get(i);
            if (t->getType() == antlr4::Token::EOF) break;
            if (isComment(t))
                return t->getLine() == stop->getLine() ? cleanDocComment({t->getText()}) : "";
            if (t->getType() == SvLexer::WHITE_SPACE) {
                if (t->getText().find('\n') != std::string::npos) break;
                continue;
            }
            const std::string text = t->getText();
            if (separated || (text != "," && text != ";")) break;
            separated = true;
        }
        return "";
    }

    std::string docFor(antlr4::ParserRuleContext* ctx) const {
        if (!ctx->getStart()) return "";
        const antlr4::Token* anchor = declarationAnchor(ctx);
        std::string doc = docAbove(anchor);
        return doc.empty() ? docAfter(anchor, ctx) : doc;
    }

    void extractParams(SvParser::List_of_param_assignmentsContext* list,
                        const std::string& typeName = "") {
        if (!list) return;
        for (auto* pa : list->param_assignment()) {
            auto* pi = pa->parameter_identifier();
            if (!pi || !pi->IDENTIFIER()) continue;
            pushId(ParseRecordKind::Parameter, pi->IDENTIFIER(), pa, currentScope(), typeName);
        }
    }

    // Detail = the default type: a user type's name, `$string`/`$event`, a
    // built-in's text, "" for none (plan.md §6.21 step 1).
    void extractTypeParams(SvParser::List_of_type_assignmentsContext* list) {
        if (!list) return;
        for (auto* ta : list->type_assignment()) {
            auto* ti = ta->type_identifier();
            if (!ti || !ti->IDENTIFIER()) continue;
            std::string detail, typeArgs;
            if (auto* dt = ta->data_type()) {
                recordTypeRef(dt);
                detail = builtinBareTypeTag(dt);
                if (detail.empty()) detail = dataTypeName(dt);
                if (detail.empty()) detail = m_tokens->getText(dt);
                typeArgs = dataTypeArgs(dt); // `type W = fifo #(T)` (plan.md §6.45 S1)
            }
            const size_t before = m_records.size();
            pushId(ParseRecordKind::TypeParameter, ti->IDENTIFIER(), ta, currentScope(), detail);
            setTypeArgs(before, typeArgs);
        }
    }

    // Emits one InstantiationRecord per hierarchical_instance sharing `typeId`
    // (covers comma-separated instances: `Foo u0(...), u1(...);`), and an
    // Instance symbol for each named one (plan.md §6.30, "Follow-up: struct,
    // interface and hierarchical receivers").
    void recordInstantiations(
        antlr4::tree::TerminalNode* typeId,
        const std::vector<SvParser::Hierarchical_instanceContext*>& instances) {
        if (!typeId) return;
        std::string type = typeId->getText();
        int fallbackLine = static_cast<int>(typeId->getSymbol()->getLine());
        for (auto* hi : instances) {
            std::string instName;
            int line = fallbackLine;
            if (auto* noi = hi->name_of_instance()) {
                if (auto* ii = noi->instance_identifier()) {
                    if (auto* id = ii->IDENTIFIER()) {
                        instName = id->getText();
                        line = static_cast<int>(id->getSymbol()->getLine());
                        std::string detail;
                        for (size_t i = 0; i < noi->unpacked_dimension().size(); ++i)
                            detail += std::string(CONTAINER_FIXED_ARRAY) + ":";
                        // The doc is the instantiation statement's (the type comes first).
                        auto* stmt = dynamic_cast<antlr4::ParserRuleContext*>(hi->parent);
                        if (!m_bindTarget.empty()) // a bound instance (plan.md §6.74 S1)
                            pushIdInScope(ParseRecordKind::Instance, id, stmt, m_bindTarget,
                                          m_bindTarget, detail + type);
                        else
                            pushId(ParseRecordKind::Instance, id, stmt, currentScope(),
                                   detail + type);
                    }
                }
            }
            auto [file, origLine] = translateLine(line, m_sourceMap);
            m_instantiations.push_back({type, instName, origLine, file, m_conditionalGenerate > 0});
        }
    }
};

// ---------------------------------------------------------------------------
// SvTreeWalker::walk
// ---------------------------------------------------------------------------

WalkResult SvTreeWalker::walk(const std::string& source,
                               const std::vector<SourceLine>& sourceMap,
                               bool collectDocs,
                               const std::string& initialScope,
                               ParsePrediction prediction) {
    antlr4::ANTLRInputStream input(source);
    SvLexer lexer(&input);
    antlr4::CommonTokenStream tokens(&lexer);
    SvParser parser(&tokens);
    auto* simulator = parser.getInterpreter<antlr4::atn::ParserATNSimulator>();

    SvErrorListener errListener(sourceMap);
    lexer.removeErrorListeners();
    lexer.addErrorListener(&errListener);
    parser.removeErrorListeners();

    antlr4::tree::ParseTree* tree = nullptr;
    if (prediction == ParsePrediction::TwoStage) {
        // The first syntax error cancels the SLL parse (it is not reported:
        // the generated rules report before the strategy's recover throws,
        // hence no parser listener yet); the lexer's errors are reported
        // once, as each token is lexed only once.
        simulator->setPredictionMode(antlr4::atn::PredictionMode::SLL);
        parser.setErrorHandler(std::make_shared<antlr4::BailErrorStrategy>());
        try {
            tree = parser.source_text();
        } catch (const antlr4::ParseCancellationException&) {
            parser.reset();
            parser.setErrorHandler(std::make_shared<antlr4::DefaultErrorStrategy>());
        }
    }
    if (!tree) {
        simulator->setPredictionMode(prediction == ParsePrediction::SLL
                                         ? antlr4::atn::PredictionMode::SLL
                                         : antlr4::atn::PredictionMode::LL);
        parser.addErrorListener(&errListener);
        tree = parser.source_text();
    }

    SvRecordListener listener(sourceMap, &tokens, collectDocs);
    for (size_t start = 0; !initialScope.empty();) {
        const size_t sep = initialScope.find("::", start);
        listener.pushScope(initialScope.substr(start, sep - start));
        if (sep == std::string::npos) break;
        start = sep + 2;
    }
    listener.startTokens();
    antlr4::tree::ParseTreeWalker::DEFAULT.walk(&listener, tree);
    listener.finishTokens();

    // The walker's checks' errors (coverage, return) travel with the
    // syntax errors, told apart by their code (plan.md §6.72 S5, §6.73 S3).
    auto errors = errListener.errors();
    errors.insert(errors.end(), listener.coverageErrors().begin(),
                  listener.coverageErrors().end());
    return {listener.records(), std::move(errors), listener.imports(),
            listener.instantiations(), listener.calls(), listener.includeScopes(),
            listener.typeRefs(), listener.binds()};
}
