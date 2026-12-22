# cmake/SvfrontAntlrRuntime.cmake
#
#   svfront_fetch_antlr_runtime()
#       Fetches and builds the ANTLR4 C++ runtime at the tool's version
#       (ANTLR4_TOOL_VERSION, cmake/ANTLR4Tool.cmake), so generated code and
#       runtime are one version by construction. Defines antlr4_static.
#       The FetchContent name is antlr4_runtime, so a build tree holds it in
#       <build>/_deps/antlr4_runtime-{src,build}: what the next function
#       reuses.
#
#   svfront_use_antlr_runtime(BUILD_DIR <dir>)
#       For the standalone tools (tools/, and a user's own, like svlsp's
#       walk_dump), each built once per grammar: reuse the runtime already
#       built in <dir> (an svfront build tree, or that of a project that
#       includes svfront) as an imported antlr4_static, else fetch and build
#       it here (slower: once per tool build tree). The reused runtime was
#       built by <dir>'s compiler, so build the tool with the same one.
#
# Include ANTLR4Tool first (ANTLR4_TOOL_VERSION).

include(FetchContent)

function(svfront_system_includes target)
    # A vendored target's include directories become system include
    # directories for its consumers, so warnings in its headers (e.g. ANTLR's
    # hidden ParseTree::operator==) don't land in the user's translation units.
    get_target_property(_dirs ${target} INTERFACE_INCLUDE_DIRECTORIES)
    set_property(TARGET ${target} APPEND PROPERTY
        INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${_dirs})
endfunction()

macro(svfront_fetch_antlr_runtime)
    # A macro: FetchContent_MakeAvailable's targets and cache entries belong
    # in the caller's scope.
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
endmacro()

macro(svfront_use_antlr_runtime)
    cmake_parse_arguments(_svfront_rt "" "BUILD_DIR" "" ${ARGN})
    set(_svfront_rt_inc
        "${_svfront_rt_BUILD_DIR}/_deps/antlr4_runtime-src/runtime/Cpp/runtime/src")
    set(_svfront_rt_lib
        "${_svfront_rt_BUILD_DIR}/_deps/antlr4_runtime-build/runtime/libantlr4-runtime.a")
    if(TARGET antlr4_static)
        # already there
    elseif(_svfront_rt_BUILD_DIR AND EXISTS "${_svfront_rt_inc}" AND EXISTS "${_svfront_rt_lib}")
        message(STATUS "ANTLR runtime: reusing ${_svfront_rt_lib}")
        add_library(antlr4_static STATIC IMPORTED)
        set_target_properties(antlr4_static PROPERTIES
            IMPORTED_LOCATION "${_svfront_rt_lib}"
            INTERFACE_INCLUDE_DIRECTORIES "${_svfront_rt_inc}"
            INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_svfront_rt_inc}"
            INTERFACE_COMPILE_DEFINITIONS ANTLR4CPP_STATIC)
    else()
        message(STATUS "ANTLR runtime: none built in '${_svfront_rt_BUILD_DIR}' -- "
                       "fetching and building it in this tree")
        svfront_fetch_antlr_runtime()
    endif()
endmacro()
