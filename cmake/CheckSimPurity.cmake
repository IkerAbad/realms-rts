# Barrier for rule 2 (determinism) and rule 1 (separation of sim and presentation).
# No compiler offers a portable option to forbid float, so it is
# rejected by text. It runs as a CTest test: cmake -DSIM_DIR=... -P this_file
#
# Tokens forbidden in src/sim/:
#   float, double, long double      -> not deterministic across compilers and CPUs
#   <cmath>, <chrono>, <random>     -> floating-point maths, real clock, system RNG
#   unordered_map, unordered_set    -> the iteration order changes between libstdc++, libc++ and the MSVC STL
#   std::rand, srand, time(         -> global RNG and clock
#   SDL, imgui, <thread>, <fstream>, <iostream>, <filesystem> -> I/O or platform
if(NOT DEFINED SIM_DIR)
    message(FATAL_ERROR "-DSIM_DIR=<path to src/sim> is missing")
endif()

set(forbidden_patterns
    "(^|[^A-Za-z0-9_])float([^A-Za-z0-9_]|$)"
    "(^|[^A-Za-z0-9_])double([^A-Za-z0-9_]|$)"
    "#include[ \t]*<cmath>"
    "#include[ \t]*<math\\.h>"
    "#include[ \t]*<chrono>"
    "#include[ \t]*<random>"
    "#include[ \t]*<thread>"
    "#include[ \t]*<fstream>"
    "#include[ \t]*<iostream>"
    "#include[ \t]*<filesystem>"
    "unordered_(map|set|multimap|multiset)"
    "std::rand[^a-z_]"
    "(^|[^A-Za-z0-9_])srand[ \t]*\\("
    "(^|[^A-Za-z0-9_:])time[ \t]*\\("
    "SDL"
    "imgui"
)

file(GLOB_RECURSE sim_files "${SIM_DIR}/*.hpp" "${SIM_DIR}/*.cpp")
set(violations 0)
foreach(file IN LISTS sim_files)
    # CMake lists break on ';' and on unbalanced brackets; they are neutralised
    # before splitting into lines. No pattern depends on those characters.
    file(READ "${file}" content)
    string(REPLACE ";" "," content "${content}")
    string(REPLACE "[" "(" content "${content}")
    string(REPLACE "]" ")" content "${content}")
    string(REPLACE "\\" "/" content "${content}")
    string(REPLACE "\n" ";" lines "${content}")
    set(line_no 0)
    foreach(line IN LISTS lines)
        math(EXPR line_no "${line_no} + 1")
        # Whole-line comments are ignored so that the ban can be documented.
        if(line MATCHES "^[ \t]*//")
            continue()
        endif()
        foreach(pattern IN LISTS forbidden_patterns)
            if(line MATCHES "${pattern}")
                message(SEND_ERROR "${file}:${line_no}: token forbidden in the simulation (${pattern}): ${line}")
                math(EXPR violations "${violations} + 1")
            endif()
        endforeach()
    endforeach()
endforeach()

list(LENGTH sim_files file_count)
if(violations GREATER 0)
    message(FATAL_ERROR "src/sim/: ${violations} violations in ${file_count} files")
endif()
message(STATUS "src/sim/ clean: ${file_count} files checked")
