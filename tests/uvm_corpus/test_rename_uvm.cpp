#include <catch2/catch_test_macros.hpp>
#include "lsp/references.h"
#include "lsp/rename.h"
#include "uvm_corpus_fixture.h"
#include <chrono>
#include <lsp/error.h>
#include <set>
#include <tuple>

// textDocument/rename against the real, full UVM corpus DB (plan.md §6.22
// follow-up, §6.48 S5). Rename edits exactly the occurrences references
// reports (RenameProvider -> ReferencesProvider::findOccurrences), so each
// case checks the WorkspaceEdit against references at the same position, and
// that every edit covers the old name in the file's text. The positions are
// the hand-checked ones of test_references_uvm.cpp.

namespace {

using Loc = std::tuple<std::string, unsigned, unsigned>; // uri path, 0-based line, col

std::optional<std::string> corpusText(const std::string& path)
{
    try {
        return readCorpusFile(path);
    } catch (...) {
        return std::nullopt;
    }
}

std::set<Loc> refsAt(const std::string& relPath, unsigned line, unsigned col)
{
    lsp::ReferenceParams p;
    p.textDocument.uri           = uriForRelPath(relPath);
    p.position.line              = line;
    p.position.character         = col;
    p.context.includeDeclaration = true;
    auto result = ReferencesProvider::getReferences(p, uvmCorpusDb(), readCorpusFile(relPath),
                                                    corpusText);
    std::set<Loc> out;
    if (result.isNull()) return out;
    for (const auto& loc : result.value())
        out.insert({std::string(loc.uri.path()), loc.range.start.line, loc.range.start.character});
    return out;
}

lsp::TextDocument_RenameResult renameAt(const std::string& relPath, unsigned line, unsigned col,
                                        const std::string& newName)
{
    lsp::RenameParams p;
    p.textDocument.uri    = uriForRelPath(relPath);
    p.position.line       = line;
    p.position.character  = col;
    p.newName             = newName;
    return RenameProvider::getRename(p, uvmCorpusDb(), readCorpusFile(relPath), corpusText);
}

// The edits' start positions; each edit must replace exactly `oldName`.
std::set<Loc> editsOf(const lsp::TextDocument_RenameResult& result, const std::string& oldName,
                      const std::string& newName, size_t* count = nullptr)
{
    std::set<Loc> out;
    if (result.isNull()) return out;
    REQUIRE(result.value().changes.has_value());
    size_t n = 0;
    for (const auto& [uri, edits] : *result.value().changes) {
        const std::string path{uri.path()};
        const std::string text = readCorpusFile(path); // absolute: `/` keeps it
        for (const auto& e : edits) {
            INFO(path << ":" << e.range.start.line << ":" << e.range.start.character);
            CHECK(e.newText == newName);
            CHECK(e.range.start.line == e.range.end.line);
            CHECK(e.range.end.character - e.range.start.character == oldName.size());
            size_t off = 0;
            for (unsigned l = 0; l < e.range.start.line; ++l) off = text.find('\n', off) + 1;
            CHECK(text.compare(off + e.range.start.character, oldName.size(), oldName) == 0);
            out.insert({path, e.range.start.line, e.range.start.character});
            ++n;
        }
    }
    if (count) *count = n;
    return out;
}

} // namespace

TEST_CASE("rename: uvm_barrier::cancel edits only its declaration, not uvm_event_base's",
          "[uvm_corpus][rename]") {
    const auto result = renameAt("base/uvm_barrier.svh", 200, 24, "abort");
    const auto edits = editsOf(result, "cancel", "abort");
    CHECK(edits.size() == 1);
    CHECK(edits == refsAt("base/uvm_barrier.svh", 200, 24));
}

TEST_CASE("rename: uvm_event_base::cancel edits the call through a uvm_event#(T) field too",
          "[uvm_corpus][rename]") {
    const auto result = renameAt("base/uvm_event.svh", 232, 26, "abort");
    const auto edits = editsOf(result, "cancel", "abort");
    CHECK(edits.size() == 2);
    CHECK(edits == refsAt("base/uvm_event.svh", 232, 26));
}

TEST_CASE("rename: uvm_comparer::set_threshold edits the prototype and the out-of-class body",
          "[uvm_corpus][rename]") {
    const auto result = renameAt("base/uvm_comparer.svh", 101, 31, "set_limit");
    const auto edits = editsOf(result, "set_threshold", "set_limit");
    CHECK(edits.size() == 2);
    CHECK(edits == refsAt("base/uvm_comparer.svh", 101, 31));
}

TEST_CASE("rename: a name used throughout the corpus edits every reference, and times it",
          "[uvm_corpus][rename][timing]") {
    // uvm_object::get_full_name -- an override family across the corpus.
    const std::string path = "base/uvm_object.svh";
    const std::string text = readCorpusFile(path);
    unsigned line = 0;
    size_t col = std::string::npos, start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        const std::string l = text.substr(start, end - start);
        if (l.find("function string get_full_name") != std::string::npos) {
            col = l.find("get_full_name");
            break;
        }
        start = end + 1;
        ++line;
    }
    REQUIRE(col != std::string::npos);
    const auto t0 = std::chrono::steady_clock::now();
    const auto result = renameAt(path, line, static_cast<unsigned>(col), "full_path");
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0).count();
    size_t count = 0;
    const auto edits = editsOf(result, "get_full_name", "full_path", &count);
    WARN("rename(get_full_name): " << count << " edits in " << ms << " ms");
    CHECK(edits.size() > 10);
    CHECK(count == edits.size()); // no position edited twice
    CHECK(edits == refsAt(path, line, static_cast<unsigned>(col)));
    CHECK(ms < 30000);
}

TEST_CASE("rename: a constructor and an illegal new name are refused",
          "[uvm_corpus][rename]") {
    // An illegal identifier, at a real method.
    CHECK_THROWS_AS(renameAt("base/uvm_barrier.svh", 200, 24, "1abort"), lsp::RequestError);
    // `new`: base/uvm_barrier.svh's constructor.
    const std::string text = readCorpusFile("base/uvm_barrier.svh");
    unsigned line = 0;
    size_t col = std::string::npos, start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        const std::string l = text.substr(start, end - start);
        if (l.find("function new") != std::string::npos) {
            col = l.find("new");
            break;
        }
        start = end + 1;
        ++line;
    }
    REQUIRE(col != std::string::npos);
    CHECK_THROWS_AS(renameAt("base/uvm_barrier.svh", line, static_cast<unsigned>(col), "make"),
                    lsp::RequestError);
}
