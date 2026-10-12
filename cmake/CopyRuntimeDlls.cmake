# Usage: cmake -DEXE=<path to exe> -DSEARCH_DIR=<dir with DLLs> -P CopyRuntimeDlls.cmake
# Recursively resolves the DLLs the exe depends on and copies the non-system ones next to it.
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()


file(GET_RUNTIME_DEPENDENCIES
    EXECUTABLES "${EXE}"
    RESOLVED_DEPENDENCIES_VAR resolved
    UNRESOLVED_DEPENDENCIES_VAR unresolved
    CONFLICTING_DEPENDENCIES_PREFIX conflicts
    DIRECTORIES "${SEARCH_DIR}"
    PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-"
    POST_EXCLUDE_REGEXES ".*[/\\\\][Ww][Ii][Nn][Dd][Oo][Ww][Ss][/\\\\].*"
)

get_filename_component(exe_dir "${EXE}" DIRECTORY)

# A DLL copied next to the exe by an earlier build and its original in SEARCH_DIR show up as
# "conflicting" (they're found from different folders); they're the same file, so use the original.
foreach(name IN LISTS conflicts_FILENAMES)
    foreach(path IN LISTS conflicts_${name})
        get_filename_component(dir "${path}" DIRECTORY)
        if(NOT dir STREQUAL exe_dir)
            list(APPEND resolved "${path}")
            break()
        endif()
    endforeach()
endforeach()

foreach(dll IN LISTS resolved)
    get_filename_component(dir "${dll}" DIRECTORY)
    if(NOT dir STREQUAL exe_dir)
        file(COPY "${dll}" DESTINATION "${exe_dir}")
    endif()
endforeach()

if(unresolved)
    message(WARNING "Unresolved runtime DLLs: ${unresolved}")
endif()
