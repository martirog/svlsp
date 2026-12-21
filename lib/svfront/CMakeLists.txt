# svfront -- a SystemVerilog preprocessor and ANTLR4 parser (plan.md §6.47).
#
# Builds on its own (`cmake -S . -B build`) or as part of another project
# (`add_subdirectory`, FetchContent). Targets:
#   svfront::svfront  the preprocessor, the parse (parseSource), the source
#                     map, doc comments, file and path helpers
#   svfront::parser   the parser generated from grammar/Sv.g4 (SvLexer.h,
#                     SvParser.h, ...); PUBLIC on svfront::svfront, since
#                     anyone walking the tree needs it
#
# Options (all default ON when svfront is the top-level project, OFF when a
# parent includes it; a parent sets them before add_subdirectory):
#   SVFRONT_BUILD_TESTS  build svfront_tests and register it with CTest
#   SVFRONT_WERROR       -Werror on svfront's own sources in Debug builds
#   SVFRONT_SANITIZE     ASan + UBSan in Debug builds; the link flags are on
#                        svfront::svfront's interface, so an executable that
#                        links it gets the runtimes
#   SVFRONT_CXX20_HINT   (a variable) text added to the C++20 probe's error
cmake_minimum_required(VERSION 3.24)
project(svfront VERSION 0.1.0 LANGUAGES CXX)

option(SVFRONT_BUILD_TESTS "Build svfront's unit tests" ${PROJECT_IS_TOP_LEVEL})
option(SVFRONT_WERROR "-Werror on svfront's sources in Debug" ${PROJECT_IS_TOP_LEVEL})
option(SVFRONT_SANITIZE "ASan + UBSan in Debug" ${PROJECT_IS_TOP_LEVEL})

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    enable_testing()
endif()

# ---------------------------------------------------------------------------
# A compiler with the C++20 features the code uses (cmake/cxx20_probe.cpp).
# ---------------------------------------------------------------------------
if(NOT SVFRONT_CXX20_HINT)
    set(SVFRONT_CXX20_HINT
        "Use GCC >= 10 or Clang >= 14 with a C++20 standard library: pass "
        "-DCMAKE_CXX_COMPILER=... (in a fresh build directory).")
endif()
if(NOT "cxx_std_20" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    message(FATAL_ERROR
        "${CMAKE_CXX_COMPILER} (${CMAKE_CXX_COMPILER_ID} "
        "${CMAKE_CXX_COMPILER_VERSION}) has no C++20 mode.\n"
        ${SVFRONT_CXX20_HINT})
endif()
try_compile(SVFRONT_CXX20_PROBE_OK
    "${CMAKE_CURRENT_BINARY_DIR}/cxx20_probe"
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/cxx20_probe.cpp"
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    OUTPUT_VARIABLE _svfront_cxx20_probe_log
)
if(NOT SVFRONT_CXX20_PROBE_OK)
    message(FATAL_ERROR
        "${CMAKE_CXX_COMPILER} (${CMAKE_CXX_COMPILER_ID} "
        "${CMAKE_CXX_COMPILER_VERSION}) can't build C++20 code: "
        "cmake/cxx20_probe.cpp failed to compile.\n"
        ${SVFRONT_CXX20_HINT} "\n"
        "${_svfront_cxx20_probe_log}")
endif()

# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(FetchContent)
include(ANTLR4Tool)
include(SvfrontGenerateParser)

# A vendored target's include directories become system include directories
# for its consumers, so warnings in its headers (e.g. ANTLR's hidden
# ParseTree::operator==) don't land in svfront's translation units.
function(svfront_system_includes target)
    get_target_property(_dirs ${target} INTERFACE_INCLUDE_DIRECTORIES)
    set_property(TARGET ${target} APPEND PROPERTY
        INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${_dirs})
endfunction()

# The ANTLR4 C++ runtime, the tool's version (cmake/ANTLR4Tool.cmake), so
# generated code and runtime are one version by construction. A parent that
# already has the target keeps its own. The name antlr4_runtime is what
# tools/grammar_profile finds under <build>/_deps.
if(NOT TARGET antlr4_static)
    FetchContent_Declare(
        antlr4_runtime
        GIT_REPOSITORY https://github.com/antlr/antlr4.git
        GIT_TAG        ${ANTLR4_TOOL_VERSION}
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  runtime/Cpp
    )
    set(ANTLR_BUILD_CPP_TESTS  OFF CACHE BOOL "" FORCE) # else it fetches and builds googletest
    set(ANTLR4_INSTALL         OFF CACHE BOOL "" FORCE)
    set(WITH_DEMO              FALSE CACHE BOOL "" FORCE)
    set(ANTLR_BUILD_SHARED     OFF CACHE BOOL "" FORCE) # only antlr4_static is linked
    set(DISABLE_WARNINGS       ON  CACHE BOOL "" FORCE) # vendored
    FetchContent_MakeAvailable(antlr4_runtime)
    svfront_system_includes(antlr4_static)
endif()

# ---------------------------------------------------------------------------
# Compile options for svfront's own sources -- PRIVATE, so a project using
# svfront never inherits -Werror. The same flags as svlsp's, so one build
# never mixes sanitized and unsanitized code.
# ---------------------------------------------------------------------------
add_library(svfront_options INTERFACE)
target_compile_options(svfront_options INTERFACE -Wall -Wextra -Wpedantic)
if(SVFRONT_WERROR)
    target_compile_options(svfront_options INTERFACE $<$<CONFIG:Debug>:-Werror>)
endif()
if(SVFRONT_SANITIZE)
    target_compile_options(svfront_options INTERFACE
        $<$<CONFIG:Debug>:-fsanitize=address,undefined>
        $<$<CONFIG:Debug>:-fno-omit-frame-pointer>)
    target_link_options(svfront_options INTERFACE
        $<$<CONFIG:Debug>:-fsanitize=address,undefined>)
endif()

# ---------------------------------------------------------------------------
# The parser and the library
# ---------------------------------------------------------------------------
svfront_generate_parser(svfront_parser
    GRAMMAR "${CMAKE_CURRENT_SOURCE_DIR}/grammar/Sv.g4"
    OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/antlr4")
add_library(svfront::parser ALIAS svfront_parser)

add_library(svfront STATIC
    src/compiler_directive_stripper.cpp
    src/sv_preprocessor.cpp
    src/sv_parse.cpp
    src/doc_comment.cpp
    src/file_utils.cpp
    src/path_names.cpp
    src/content_hash.cpp
)
add_library(svfront::svfront ALIAS svfront)
target_include_directories(svfront PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(svfront PUBLIC cxx_std_20)
target_link_libraries(svfront PUBLIC svfront_parser PRIVATE svfront_options)
if(SVFRONT_SANITIZE)
    # The sanitized objects need the runtimes wherever svfront is linked.
    target_link_options(svfront INTERFACE $<$<CONFIG:Debug>:-fsanitize=address,undefined>)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(SVFRONT_BUILD_TESTS)
    # A parent that declared Catch2 first wins (FetchContent: the first
    # declaration of a name is used); svlsp pins the same tag.
    if(NOT TARGET Catch2::Catch2WithMain)
        FetchContent_Declare(
            Catch2
            GIT_REPOSITORY https://github.com/catchorg/Catch2.git
            GIT_TAG        v3.8.1
        )
        FetchContent_MakeAvailable(Catch2)
    endif()
    add_executable(svfront_tests
        tests/test_sv_parser.cpp
        tests/test_sv_parse.cpp
        tests/test_sv_preprocessor.cpp
        tests/test_compiler_directive_stripper.cpp
        tests/test_content_hash.cpp
        tests/test_path_names.cpp
        tests/test_doc_comments.cpp
    )
    target_compile_definitions(svfront_tests PRIVATE
        SV_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/examples")
    target_link_libraries(svfront_tests PRIVATE svfront svfront_options Catch2::Catch2WithMain)
    add_test(NAME svfront COMMAND svfront_tests)
endif()
