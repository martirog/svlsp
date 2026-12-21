# cmake/SvfrontGenerateParser.cmake
#
#   svfront_generate_parser(<target> GRAMMAR <file.g4> [OUTPUT_DIR <dir>])
#
# Generates the C++ lexer, parser, listener and visitor from a SystemVerilog
# grammar and builds them as the static library <target>, linked PUBLIC to
# the ANTLR runtime and Threads, with the generated headers (SvLexer.h,
# SvParser.h, ...) as system includes and no warnings (machine-generated).
#
# The generated classes are named after the grammar (`grammar Sv;`), and
# ANTLR wants the file name to match, so the grammar is copied to Sv.g4 in
# the output directory first; configure_file makes an edit re-run the
# generation. A tool that profiles an edited copy (tools/grammar_profile)
# calls this with its own GRAMMAR, so both build the parser one way.
#
# Needs ANTLR4_TOOL_COMMAND (cmake/ANTLR4Tool.cmake) and the antlr4_static
# target (the runtime) to exist.

function(svfront_generate_parser target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "GRAMMAR;OUTPUT_DIR" "")
    if(NOT ARG_GRAMMAR)
        message(FATAL_ERROR "svfront_generate_parser(${target}): GRAMMAR is required")
    endif()
    if(NOT ARG_OUTPUT_DIR)
        set(ARG_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/${target}")
    endif()
    set(_gen "${ARG_OUTPUT_DIR}")
    set(_copy "${_gen}/grammar/Sv.g4")
    configure_file("${ARG_GRAMMAR}" "${_copy}" COPYONLY)

    set(_names SvLexer SvParser SvListener SvVisitor SvBaseListener SvBaseVisitor)
    set(_cpp "")
    set(_h "")
    foreach(_n IN LISTS _names)
        list(APPEND _cpp "${_gen}/${_n}.cpp")
        list(APPEND _h "${_gen}/${_n}.h")
    endforeach()

    add_custom_command(
        OUTPUT ${_cpp} ${_h}
        COMMAND ${ANTLR4_TOOL_COMMAND} -Dlanguage=Cpp -visitor -o "${_gen}" "${_copy}"
        DEPENDS "${_copy}"
        COMMENT "Generating the SystemVerilog parser from ${ARG_GRAMMAR}"
        VERBATIM
    )
    add_library(${target} STATIC ${_cpp})
    # With an absolute grammar path, -o puts the files in ${_gen} itself.
    target_include_directories(${target} SYSTEM PUBLIC "${_gen}")
    # Threads: the runtime's std::call_once throws ("Unknown error -1") in a
    # program without libpthread, and with glibc < 2.34 (pthreads apart from
    # libc) a linker defaulting to --as-needed drops -lpthread from one that
    # calls no pthread function itself -- svfront_tests in Release did.
    find_package(Threads REQUIRED)
    target_link_libraries(${target} PUBLIC antlr4_static Threads::Threads)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_libraries(${target} PUBLIC
            "-Wl,--push-state,--no-as-needed,-lpthread,--pop-state")
    endif()
    target_compile_options(${target} PRIVATE -w)
endfunction()
