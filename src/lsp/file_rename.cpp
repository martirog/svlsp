#include "file_rename.h"
#include <filesystem>
#include <map>

namespace fs = std::filesystem;

namespace {

std::string normal(const std::string& p)
{
    return fs::path(p).lexically_normal().generic_string();
}

// `path` relative to directory `dir`, when it lies under it; else nullopt.
std::optional<std::string> under(const std::string& dir, const std::string& path)
{
    std::string d = normal(dir);
    if (!d.empty() && d.back() != '/') d += '/';
    if (path.size() > d.size() && path.compare(0, d.size(), d) == 0) return path.substr(d.size());
    return std::nullopt;
}

} // namespace

FileRenameProvider::Result FileRenameProvider::willRename(
    const lsp::RenameFilesParams& params, const SymbolDatabase& db,
    const std::function<std::optional<std::string>(const std::string&)>& textOf)
{
    Result result;
    // Old path -> new path, for each file renamed, a folder's included
    // files among them.
    std::map<std::string, std::string> moved;
    std::optional<std::vector<std::string>> known;
    for (const auto& f : params.files) {
        const std::string oldPath = normal(std::string(lsp::DocumentUri::parse(f.oldUri).path()));
        const std::string newPath = normal(std::string(lsp::DocumentUri::parse(f.newUri).path()));
        moved[oldPath] = newPath;
        // A folder (it still exists: this is asked before the rename): the
        // known files under it.
        std::error_code ec;
        if (!fs::is_directory(oldPath, ec)) continue;
        if (!known) known = db.allFilePaths();
        for (const auto& p : *known)
            if (auto rel = under(oldPath, p)) moved[p] = newPath + "/" + *rel;
    }

    std::map<std::string, lsp::Array<lsp::TextEdit>> edits; // by includer
    for (const auto& [oldPath, newPath] : moved) {
        for (const auto& site : db.includeSitesOf(oldPath)) {
            if (!site.schema.empty()) continue; // a library's
            const auto text = textOf(site.includerPath);
            if (!text) continue;
            // The site's line, and the name written there.
            size_t pos = 0;
            for (int l = 1; l < site.line && pos != std::string::npos; ++l) {
                pos = text->find('\n', pos);
                if (pos != std::string::npos) ++pos;
            }
            if (pos == std::string::npos) continue;
            const size_t eol = std::min(text->find('\n', pos), text->size());
            const std::string line = text->substr(pos, eol - pos);
            const size_t inc = line.find("`include");
            if (inc == std::string::npos) continue;
            const size_t q0 = line.find_first_of("\"<", inc);
            if (q0 == std::string::npos) continue;
            const size_t q1 = line.find(line[q0] == '"' ? '"' : '>', q0 + 1);
            if (q1 == std::string::npos) continue;
            const std::string written = line.substr(q0 + 1, q1 - q0 - 1);
            const std::string writtenN = normal(written);

            std::optional<std::string> newName;
            if (fs::path(written).is_absolute()) {
                newName = newPath;
            } else if (oldPath.size() > writtenN.size() &&
                       oldPath.compare(oldPath.size() - writtenN.size(), writtenN.size(), writtenN) == 0 &&
                       oldPath[oldPath.size() - writtenN.size() - 1] == '/') {
                // The directory it resolved through.
                const std::string base = oldPath.substr(0, oldPath.size() - writtenN.size() - 1);
                newName = under(base, newPath);
            }
            if (!newName) newName = under(fs::path(site.includerPath).parent_path().generic_string(), newPath);
            if (!newName) {
                result.warnings.push_back(site.includerPath + ":" + std::to_string(site.line) +
                                          ": `include \"" + written + "\" not updated: no include "
                                          "directory reaches " + newPath);
                continue;
            }
            if (*newName == written) continue;
            const lsp::uint l = static_cast<lsp::uint>(site.line - 1);
            auto& list = edits[site.includerPath];
            const lsp::Range range{{l, static_cast<lsp::uint>(q0 + 1)}, {l, static_cast<lsp::uint>(q1)}};
            bool dup = false;
            for (const auto& e : list) dup = dup || (e.range.start.line == l);
            if (!dup) list.push_back(lsp::TextEdit{.range = range, .newText = *newName});
        }
    }
    if (!edits.empty()) {
        result.edit.changes = lsp::Map<lsp::DocumentUri, lsp::Array<lsp::TextEdit>>{};
        for (auto& [path, list] : edits)
            (*result.edit.changes)[lsp::DocumentUri::fromPath(path)] = std::move(list);
    }
    return result;
}
