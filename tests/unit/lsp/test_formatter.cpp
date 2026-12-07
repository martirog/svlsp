// Formatting through an external formatter (plan.md §6.65).

#include <catch2/catch_test_macros.hpp>
#include "lsp/formatter.h"
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

// `text` with `edits` applied (non-overlapping; applied last first).
std::string applyEdits(std::string text, lsp::Array<lsp::TextEdit> edits)
{
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '\n') starts.push_back(i + 1);
    auto off = [&](const lsp::Position& p) {
        return p.line < starts.size() ? starts[p.line] + p.character : text.size();
    };
    std::sort(edits.begin(), edits.end(), [&](const auto& a, const auto& b) {
        return off(a.range.start) > off(b.range.start);
    });
    for (const auto& e : edits) {
        const size_t b = off(e.range.start), x = off(e.range.end);
        text.replace(b, x - b, e.newText);
    }
    return text;
}

std::string script(const std::string& name, const std::string& body)
{
    const fs::path dir = fs::temp_directory_path() / "svlsp_test_formatter";
    fs::create_directories(dir);
    const fs::path p = dir / name;
    { std::ofstream(p) << "#!/bin/sh\n" << body; }
    fs::permissions(p, fs::perms::owner_all);
    return p.string();
}

} // namespace

TEST_CASE("Formatter: a line diff keeps unchanged lines in place", "[formatter]")
{
    const std::string a = "a\nb\nc\nd\ne\n";
    for (const std::string b : {"a\nb\nc\nd\ne\n", "a\nB\nc\nd\nE\n", "x\na\nb\nc\nd\ne\ny\n",
                                "a\nc\ne\n", "", "a\nb\nc\nd\ne", "q\n"}) {
        const auto edits = lineDiffEdits(a, b);
        CHECK(applyEdits(a, edits) == b);
    }
    CHECK(lineDiffEdits(a, a).empty());
    // Only the changed lines are touched.
    const auto two = lineDiffEdits(a, "a\nB\nc\nd\nE\n");
    REQUIRE(two.size() == 2);
    CHECK(two[0].range.start.line == 1);
    CHECK(two[0].range.end.line == 2);
    CHECK(two[0].newText == "B\n");
    // A last line without a newline.
    CHECK(applyEdits("a\nb", lineDiffEdits("a\nb", "a\nB")) == "a\nB");
    CHECK(applyEdits("a\nb", lineDiffEdits("a\nb", "a\nb\nc\n")) == "a\nb\nc\n");
}

TEST_CASE("Formatter: runs the command and reports its failures", "[formatter]")
{
    const std::string text = "module m;\nendmodule\n";
    const auto upper = script("upper.sh", "tr a-z A-Z\n");
    auto r = FormattingProvider::format(text, {upper}, {}, "", std::nullopt);
    REQUIRE(std::holds_alternative<lsp::Array<lsp::TextEdit>>(r));
    CHECK(applyEdits(text, std::get<lsp::Array<lsp::TextEdit>>(r)) == "MODULE M;\nENDMODULE\n");

    const auto failing = script("fail.sh", "cat >/dev/null; echo 'line 1: bad' >&2; exit 3\n");
    r = FormattingProvider::format(text, {failing}, {}, "", std::nullopt);
    REQUIRE(std::holds_alternative<std::string>(r));
    CHECK(std::get<std::string>(r).find("exit 3") != std::string::npos);
    CHECK(std::get<std::string>(r).find("line 1: bad") != std::string::npos);

    const auto slow = script("slow.sh", "sleep 5\n");
    r = FormattingProvider::format(text, {slow}, {}, "", std::nullopt, 300);
    REQUIRE(std::holds_alternative<std::string>(r));
    CHECK(std::get<std::string>(r).find("took longer") != std::string::npos);

    // Exits without reading its input: no SIGPIPE.
    const auto early = script("early.sh", "exit 0\n");
    r = FormattingProvider::format(std::string(1 << 20, 'x'), {early}, {}, "", std::nullopt);
    REQUIRE(std::holds_alternative<std::string>(r));
    CHECK(std::get<std::string>(r).find("wrote nothing") != std::string::npos);

    r = FormattingProvider::format(text, {"/nonexistent/fmt"}, {}, "", std::nullopt);
    REQUIRE(std::holds_alternative<std::string>(r));
    CHECK(std::get<std::string>(r).find("did not start") != std::string::npos);

    r = FormattingProvider::format(text, {}, {}, "", std::nullopt);
    REQUIRE(std::holds_alternative<std::string>(r));
    CHECK(std::get<std::string>(r).find("no formatter") != std::string::npos);
}

TEST_CASE("Formatter: a range passes its 1-based lines; the command runs in its directory",
          "[formatter]")
{
    const std::string text = "a\nb\nc\n";
    // Prints its arguments and working directory's name as the first line.
    const auto args = script("args.sh", "cat >/dev/null; echo \"$* $(basename \"$PWD\")\"; printf 'b\\nc\\n'\n");
    auto r = FormattingProvider::format(text, {args}, {"--lines", "{startLine}-{endLine}"},
                                        fs::temp_directory_path().string(),
                                        std::pair<unsigned, unsigned>{1, 2});
    REQUIRE(std::holds_alternative<lsp::Array<lsp::TextEdit>>(r));
    CHECK(applyEdits(text, std::get<lsp::Array<lsp::TextEdit>>(r)) ==
          "--lines 2-3 " + fs::temp_directory_path().filename().string() + "\nb\nc\n");
    // Without rangeArgs: no range formatting.
    r = FormattingProvider::format(text, {args}, {}, "", std::pair<unsigned, unsigned>{1, 2});
    REQUIRE(std::holds_alternative<std::string>(r));
    CHECK(std::get<std::string>(r).find("rangeArgs") != std::string::npos);
}

TEST_CASE("Formatter: a large file's scattered changes stay line edits", "[formatter]")
{
    std::string a, b;
    for (int i = 0; i < 4000; ++i) {
        a += "  line " + std::to_string(i) + ";\n";
        b += (i % 10 == 3 ? "    line " : "  line ") + std::to_string(i) + ";\n";
        if (i % 97 == 0) b += "  // inserted\n";
    }
    const auto edits = lineDiffEdits(a, b);
    CHECK(applyEdits(a, edits) == b);
    CHECK(edits.size() > 400); // not one replacement
    for (const auto& e : edits) CHECK(e.range.end.line - e.range.start.line <= 1);
}
