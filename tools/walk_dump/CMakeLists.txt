# walk_dump -- svlsp's tree walker on the parser generated from a grammar
# under test (plan.md §6.33 C2, §6.47 S4). A standalone project, not part of
# the svlsp build: one build tree per grammar. Driven by tools/walk_dump.sh.
#
#   SV_GRAMMAR         the grammar (any file name; copied to Sv.g4)
#   SVFRONT_ROOT       the svfront checkout (default lib/svfront)
#   SVFRONT_BUILD_DIR  a build tree whose ANTLR runtime is reused (default
#                      svlsp's build/release)
#
# svfront::svfront is built against svfront's own grammar, and sv_parse.cpp
# includes SvParser.h, so linking it here would give two SvParsers: the
# parse (sv_parse.cpp, doc_comment.cpp) is compiled here against SV_GRAMMAR's
# parser instead, with the walker as edited in the tree.
cmake_minimum_required(VERSION 3.24)
project(svlsp_walk_dump CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

get_filename_component(SVLSP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(SVFRONT_ROOT "${SVLSP_ROOT}/lib/svfront" CACHE PATH "svfront checkout")
set(SV_GRAMMAR "${SVFRONT_ROOT}/grammar/Sv.g4" CACHE FILEPATH "Grammar to build the parser from")
set(SVFRONT_BUILD_DIR "${SVLSP_ROOT}/build/release" CACHE PATH
    "Build tree whose ANTLR runtime is reused")

list(APPEND CMAKE_MODULE_PATH "${SVFRONT_ROOT}/cmake")
include(ANTLR4Tool)
include(SvfrontGenerateParser)
include(SvfrontAntlrRuntime)

svfront_use_antlr_runtime(BUILD_DIR "${SVFRONT_BUILD_DIR}")
svfront_generate_parser(sv_parser GRAMMAR "${SV_GRAMMAR}")

add_executable(walk_dump walk_dump.cpp
    "${SVFRONT_ROOT}/src/sv_parse.cpp"
    "${SVFRONT_ROOT}/src/doc_comment.cpp"
    "${SVFRONT_ROOT}/src/keywords.cpp"
    "${SVLSP_ROOT}/src/compiler/sv_tree_walker.cpp")
target_include_directories(walk_dump PRIVATE
    "${SVLSP_ROOT}/src" "${SVFRONT_ROOT}/include" "${SVFRONT_ROOT}/tools")
target_link_libraries(walk_dump PRIVATE sv_parser)
