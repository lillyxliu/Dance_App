# Usage: cmake -DEXE=<path to exe> -DSEARCH_DIR=<dir with DLLs> -P CopyRuntimeDlls.cmake
# Recursively resolves the DLLs the exe depends on and copies the non-system ones next to it.
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()


file(GET_RUNTIME_DEPENDENCIES
    EXECUTABLES "${EXE}"
    RESOLVED_DEPENDENCIES_VAR resolved
    UNRESOLVED_DEPENDENCIES_VAR unresolved
    DIRECTORIES "${SEARCH_DIR}"
    PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-"
    POST_EXCLUDE_REGEXES ".*[/\\\\][Ww][Ii][Nn][Dd][Oo][Ww][Ss][/\\\\].*"
)

get_filename_component(exe_dir "${EXE}" DIRECTORY)
foreach(dll IN LISTS resolved)
    file(COPY "${dll}" DESTINATION "${exe_dir}")
endforeach()

if(unresolved)
    message(WARNING "Unresolved runtime DLLs: ${unresolved}")
endif()
