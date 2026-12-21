#include "type_hierarchy.h"
#include <svfront/path_names.h>
#include "lsp/symbol_resolution.h"
#include "lsp/symbol_utils.h"
#include <algorithm>

namespace {

std::string qualifiedScope(const SymbolRow& r)
{
    return r.scope.empty() ? r.name : r.scope + "::" + r.name;
}

lsp::TypeHierarchyItem itemOf(const SymbolRow& row, const std::string& detail = {})
{
    const auto range = makeRange(row.line, row.col, static_cast<int>(row.name.size()));
    lsp::json::Object data;
    data["path"] = lsp::json::String{row.filePath};
    data["line"] = lsp::json::Integer{row.line};
    data["col"]  = lsp::json::Integer{row.col};
    lsp::TypeHierarchyItem item{
        .name           = row.name,
        .kind           = lsp::SymbolKind::Class,
        .uri            = clientUri(row.filePath),
        .range          = range,
        .selectionRange = range,
    };
    const std::string d = detail.empty() ? qualifiedScope(row) : detail;
    if (d != row.name) item.detail = d;
    item.data = lsp::json::Value{std::move(data)};
    return item;
}

// The Class row named `name` declared at (path, 1-based line, col).
std::optional<SymbolRow> classAt(SymbolDatabase& db, const std::string& name,
                                 const std::string& path, int line, int col)
{
    for (auto& r : db.findSymbolsByName(name))
        if (r.kind == "Class" && r.filePath == path && r.line == line && r.col == col) return r;
    return std::nullopt;
}

std::optional<SymbolRow> classOfItem(SymbolDatabase& db, const lsp::TypeHierarchyItem& item)
{
    if (item.data && item.data->isObject()) {
        const auto& o = item.data->object();
        const auto* p = o.find("path");
        const auto* l = o.find("line");
        const auto* c = o.find("col");
        if (p && l && c && p->isString() && l->isInteger() && c->isInteger())
            return classAt(db, item.name, p->string(), l->integer(), c->integer());
    }
    return classAt(db, item.name, svfront::pathnames::fromClient(std::string{item.uri.path()}),
                   static_cast<int>(item.selectionRange.start.line) + 1,
                   static_cast<int>(item.selectionRange.start.character));
}

// "B #(a, b)" for `cls`'s base when its `extends` passes actuals.
std::string baseDetail(SymbolDatabase& db, const SymbolRow& cls, const SymbolRow& base)
{
    const auto args = db.typeArgsOf(cls).args;
    if (args.empty() || cls.detail.empty()) return {};
    std::string joined;
    for (size_t start = 0; start <= args.size();) {
        size_t sep = args.find('\x1F', start);
        if (sep == std::string::npos) sep = args.size();
        if (!joined.empty()) joined += ", ";
        joined += args.substr(start, sep - start);
        start = sep + 1;
    }
    return qualifiedScope(base) + " #(" + joined + ")";
}

lsp::Array<lsp::TypeHierarchyItem> supertypeItems(SymbolDatabase& db, const SymbolRow& cls)
{
    lsp::Array<lsp::TypeHierarchyItem> items;
    const auto supers = classSupertypes(db, cls);
    for (size_t i = 0; i < supers.size(); ++i) {
        // The first supertype is the base when the class has one.
        const bool isBase = i == 0 && !cls.detail.empty();
        items.push_back(itemOf(supers[i], isBase ? baseDetail(db, cls, supers[i]) : ""));
    }
    return items;
}

lsp::Array<lsp::TypeHierarchyItem> subtypeItems(SymbolDatabase& db, const SymbolRow& cls)
{
    lsp::Array<lsp::TypeHierarchyItem> items;
    for (const auto& r : directSubclasses(db, cls)) items.push_back(itemOf(r));
    return items;
}

constexpr int kSub = 0, kSuper = 1, kBoth = 2;

lsp::json::Value legacyItem(SymbolDatabase& db, const SymbolRow& cls, lsp::TypeHierarchyItem item,
                            int direction, int levels)
{
    lsp::json::Value v = lsp::toJson(std::move(item));
    if (levels <= 0) return v;
    auto& obj = v.object();
    if (direction == kSub || direction == kBoth) {
        lsp::json::Array children;
        for (const auto& r : directSubclasses(db, cls))
            children.push_back(legacyItem(db, r, itemOf(r), kSub, levels - 1));
        obj["children"] = lsp::json::Value{std::move(children)};
    }
    if (direction == kSuper || direction == kBoth) {
        lsp::json::Array parents;
        const auto supers = classSupertypes(db, cls);
        for (size_t i = 0; i < supers.size(); ++i) {
            const bool isBase = i == 0 && !cls.detail.empty();
            parents.push_back(legacyItem(db, supers[i],
                                         itemOf(supers[i], isBase ? baseDetail(db, cls, supers[i]) : ""),
                                         kSuper, levels - 1));
        }
        obj["parents"] = lsp::json::Value{std::move(parents)};
    }
    return v;
}

int intField(const lsp::json::Object& o, const char* key, int fallback)
{
    const auto* v = o.find(key);
    if (!v) return fallback;
    if (v->isInteger()) return v->integer();
    if (v->isDecimal()) return static_cast<int>(v->decimal());
    return fallback;
}

} // namespace

lsp::TextDocument_PrepareTypeHierarchyResult TypeHierarchyProvider::prepare(
    const lsp::TypeHierarchyPrepareParams& params, SymbolDatabase& db, const std::string& docText)
{
    const auto r = resolveSymbolAt(db, std::string{params.textDocument.uri.path()}, docText,
                                   params.position.line, params.position.character);
    if (!r || r->row.kind != "Class") return nullptr;
    return lsp::Array<lsp::TypeHierarchyItem>{itemOf(r->row)};
}

lsp::TypeHierarchy_SupertypesResult TypeHierarchyProvider::supertypes(
    const lsp::TypeHierarchySupertypesParams& params, SymbolDatabase& db)
{
    const auto cls = classOfItem(db, params.item);
    if (!cls) return nullptr;
    return supertypeItems(db, *cls);
}

lsp::TypeHierarchy_SubtypesResult TypeHierarchyProvider::subtypes(
    const lsp::TypeHierarchySubtypesParams& params, SymbolDatabase& db)
{
    const auto cls = classOfItem(db, params.item);
    if (!cls) return nullptr;
    return subtypeItems(db, *cls);
}

lsp::json::Value TypeHierarchyProvider::legacy(const lsp::json::Value& params,
                                               const std::string& path, const std::string& text,
                                               SymbolDatabase& db)
{
    if (!params.isObject()) return nullptr;
    const auto& o = params.object();
    const auto* pos = o.find("position");
    if (!pos || !pos->isObject()) return nullptr;
    const int line = intField(pos->object(), "line", -1);
    const int character = intField(pos->object(), "character", -1);
    if (line < 0 || character < 0) return nullptr;
    int direction = intField(o, "direction", kSub);
    if (direction < kSub || direction > kBoth) direction = kSub;
    const int levels = std::clamp(intField(o, "resolve", 1), 0, 5);

    const auto r = resolveSymbolAt(db, path, text, static_cast<unsigned>(line),
                                   static_cast<unsigned>(character));
    if (!r || r->row.kind != "Class") return nullptr;
    return legacyItem(db, r->row, itemOf(r->row), direction, levels);
}
