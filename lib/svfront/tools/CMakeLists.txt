# svfront's grammar tools (plan.md §6.33 C2, §6.47 S4) -- a standalone
# project, not part of the library build: one build tree per grammar under
# test. Driven by tools/grammar_profile.sh and tools/sv_tests_compare.sh;
# see the usage there.
#
#   SV_GRAMMAR         the grammar to build the parser from (any file name;
#                      copied to Sv.g4)
#   SVFRONT_BUILD_DIR  a build tree whose ANTLR runtime is reused (an svfront
#                      build, or that of a project including svfront; default
#                      <svfront>/build/release); without one the runtime is
#                      fetched and built here
#
# Targets: grammar_profile (the parser from SV_GRAMMAR), pp_dump (svfront's
# preprocessor; it doesn't depend on the grammar).
cmake_minimum_required(VERSION 3.24)
project(svfront_tools CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

get_filename_component(SVFRONT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(SV_GRAMMAR "${SVFRONT_ROOT}/grammar/Sv.g4" CACHE FILEPATH "Grammar to build the parser from")
set(SVFRONT_BUILD_DIR "${SVFRONT_ROOT}/build/release" CACHE PATH
    "Build tree whose ANTLR runtime is reused")

list(APPEND CMAKE_MODULE_PATH "${SVFRONT_ROOT}/cmake")
include(ANTLR4Tool)
include(SvfrontGenerateParser)
include(SvfrontAntlrRuntime)

svfront_use_antlr_runtime(BUILD_DIR "${SVFRONT_BUILD_DIR}")
svfront_generate_parser(sv_parser GRAMMAR "${SV_GRAMMAR}")

add_executable(grammar_profile profile_main.cpp)
target_link_libraries(grammar_profile PRIVATE sv_parser)

add_executable(pp_dump pp_dump.cpp
    "${SVFRONT_ROOT}/src/sv_preprocessor.cpp"
    "${SVFRONT_ROOT}/src/compiler_directive_stripper.cpp"
    "${SVFRONT_ROOT}/src/doc_comment.cpp"
    "${SVFRONT_ROOT}/src/file_utils.cpp"
    "${SVFRONT_ROOT}/src/content_hash.cpp"
    "${SVFRONT_ROOT}/src/path_names.cpp"
    "${SVFRONT_ROOT}/src/keywords.cpp")
target_include_directories(pp_dump PRIVATE "${SVFRONT_ROOT}/include")
