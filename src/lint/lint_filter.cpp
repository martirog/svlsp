#include "lint/lint_filter.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <string_view>

namespace {

struct Suppressions {
    // line (1-based) -> ids ("" in the set = all) for that line alone.
    std::map<int, std::set<std::string>> lines;
    // Regions: [from, to] lines with ids; to = INT_MAX when open.
    struct Region {
        int from, to;
        std::set<std::string> ids;
    };
    std::vector<Region> regions;

    static bool hit(const std::set<std::string>& ids, const std::string& id,
                    const std::string& source)
    {
        return ids.count("") || ids.count(id) || ids.count(source);
    }
    bool suppressed(int line, const std::string& id, const std::string& source) const
    {
        if (auto it = lines.find(line); it != lines.end() && hit(it->second, id, source))
            return true;
        return std::any_of(regions.begin(), regions.end(), [&](const Region& r) {
            return r.from <= line && line <= r.to && hit(r.ids, id, source);
        });
    }
};

bool isIdChar(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.';
}

// The ids after a directive, up to the end of the line or of a block
// comment; none = {""} (all).
std::set<std::string> idsAfter(const std::string& text, size_t from)
{
    std::set<std::string> ids;
    size_t i = from;
    while (i < text.size() && text[i] != '\n') {
        if (text.compare(i, 2, "*/") == 0) break;
        if (isIdChar(text[i]) && text[i] != '-' && text[i] != '.') {
            const size_t s = i;
            while (i < text.size() && isIdChar(text[i])) ++i;
            ids.insert(text.substr(s, i - s));
        } else if (text[i] == ' ' || text[i] == '\t' || text[i] == ',') {
            ++i;
        } else {
            break; // anything else ends the list: "-- why" and the like
        }
    }
    if (ids.empty()) ids.insert("");
    return ids;
}

Suppressions suppressionsOf(const std::string& text)
{
    Suppressions s;
    std::map<std::string, int> open; // id -> region start, for svlsp-enable
    size_t pos = 0;
    while ((pos = text.find("svlsp-", pos)) != std::string::npos) {
        const size_t lineStart = text.rfind('\n', pos) == std::string::npos ? 0 : text.rfind('\n', pos) + 1;
        const std::string_view before(text.data() + lineStart, pos - lineStart);
        const bool inComment = before.find("//") != std::string_view::npos ||
                               before.find("/*") != std::string_view::npos;
        const int line = 1 + static_cast<int>(std::count(text.begin(), text.begin() + pos, '\n'));
        auto directive = [&](const char* d) {
            const size_t n = std::char_traits<char>::length(d);
            return text.compare(pos, n, d) == 0 &&
                   (pos + n >= text.size() || !isIdChar(text[pos + n]));
        };
        size_t skip = 6;
        if (inComment) {
            if (directive("svlsp-disable-next-line")) {
                skip = 23;
                for (auto& id : idsAfter(text, pos + skip)) s.lines[line + 1].insert(id);
            } else if (directive("svlsp-disable-line")) {
                skip = 18;
                for (auto& id : idsAfter(text, pos + skip)) s.lines[line].insert(id);
            } else if (directive("svlsp-disable")) {
                skip = 13;
                s.regions.push_back({line, std::numeric_limits<int>::max(), idsAfter(text, pos + skip)});
            } else if (directive("svlsp-enable")) {
                skip = 12;
                const auto ids = idsAfter(text, pos + skip);
                // Closes the open regions it names (all of them for none).
                for (auto& r : s.regions)
                    if (r.to == std::numeric_limits<int>::max() &&
                        (ids.count("") || std::any_of(r.ids.begin(), r.ids.end(),
                                                      [&](const std::string& i) { return ids.count(i); })))
                        r.to = line;
            }
        }
        pos += skip;
    }
    return s;
}

bool globsMatch(const std::string& path, const std::string& baseDir,
                const std::vector<std::string>& globs)
{
    namespace fs = std::filesystem;
    const std::string rel = fs::path(path).lexically_relative(baseDir).generic_string();
    const bool under = !rel.empty() && rel.rfind("..", 0) != 0;
    return std::any_of(globs.begin(), globs.end(), [&](const std::string& g) {
        return fs::path(g).is_absolute() ? globMatch(g, path) : under && globMatch(g, rel);
    });
}

} // namespace

std::string diagnosticId(const std::string& source, const std::string& subject)
{
    return source == "lint" && !subject.empty() ? subject : publicSourceName(source);
}

bool lintFilterApplies(const LintRuleSet* rules, const std::string* text)
{
    return (rules && !rules->overrides.empty()) ||
           (text && text->find("svlsp-") != std::string::npos);
}

std::vector<svfront::ParseError> filterDiagnostics(const LintRuleSet* rules, const std::string& path,
                                          const std::string* text, std::vector<FilterRow> rows)
{
    const Suppressions sup = text && text->find("svlsp-") != std::string::npos
                                 ? suppressionsOf(*text)
                                 : Suppressions{};
    std::vector<svfront::ParseError> out;
    out.reserve(rows.size());
    for (auto& r : rows) {
        const std::string source = publicSourceName(r.source);
        const std::string id = diagnosticId(r.source, r.subject);
        if (sup.suppressed(r.diag.line, id, source)) continue;
        int severity = r.diag.severity;
        if (rules)
            for (const auto& o : rules->overrides) {
                if (!o.source.empty() && o.source != source) continue;
                if (!o.rule.empty() && o.rule != id) continue;
                if (o.message && !std::regex_search(r.diag.message, o.message->regex)) continue;
                if (!o.files.empty() && !globsMatch(path, rules->baseDir, o.files)) continue;
                if (globsMatch(path, rules->baseDir, o.excludeFiles)) continue;
                severity = o.severity; // the last match wins
            }
        if (severity == 0) continue;
        r.diag.severity = severity;
        r.diag.code = id;
        out.push_back(std::move(r.diag));
    }
    return out;
}
