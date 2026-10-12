cmake_minimum_required(VERSION 3.20)

project(Dance_App)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# ---- SFML (window, graphics) ----
FetchContent_Declare(
    SFML
    GIT_REPOSITORY https://github.com/SFML/SFML.git
    GIT_TAG 3.0.2
)
FetchContent_MakeAvailable(SFML)

# ---- Dear ImGui + ImGui-SFML (UI) ----
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9b
)
FetchContent_MakeAvailable(imgui)

set(IMGUI_DIR ${imgui_SOURCE_DIR})
set(IMGUI_SFML_FIND_SFML OFF)
FetchContent_Declare(
    imgui-sfml
    GIT_REPOSITORY https://github.com/SFML/imgui-sfml.git
    GIT_TAG v3.0
)
FetchContent_MakeAvailable(imgui-sfml)

# ---- OpenCV (video decoding; installed via MSYS2: mingw-w64-ucrt-x86_64-opencv) ----
find_package(OpenCV REQUIRED COMPONENTS core imgproc videoio)

add_executable(Dance_App
    src/main.cpp
    src/VideoPlayer.cpp
    src/FileDialog.cpp
    src/BeatTimeline.cpp
    src/TimelineWidget.cpp
)

target_include_directories(Dance_App PRIVATE src)

target_compile_definitions(Dance_App PRIVATE
    DANCE_APP_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
)

target_link_libraries(Dance_App PRIVATE
    SFML::Graphics
    ImGui-SFML::ImGui-SFML
    ${OpenCV_LIBS}
)

if(WIN32)
    target_link_libraries(Dance_App PRIVATE comdlg32)
endif()

if(MINGW)
    # OpenCV is a shared library, so a fully -static exe isn't possible anymore.
    # Instead, copy every DLL the exe needs (OpenCV, FFmpeg, libstdc++, ...) from
    # the MSYS2 bin folder next to the exe. Windows searches the exe's folder
    # first, so the old C:\mingw64\bin\libstdc++-6.dll on PATH is never picked up.
    get_filename_component(MINGW_BIN_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    add_custom_command(TARGET Dance_App POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:Dance_App>
            -DSEARCH_DIR=${MINGW_BIN_DIR}
            -P ${CMAKE_SOURCE_DIR}/cmake/CopyRuntimeDlls.cmake
        COMMENT "Copying runtime DLLs next to Dance_App.exe"
    )
endif()

# ---- Tests ----
enable_testing()
add_executable(BeatTimelineTests
    tests/BeatTimelineTests.cpp
    src/BeatTimeline.cpp
)
target_include_directories(BeatTimelineTests PRIVATE src)
if(MINGW)
    target_link_options(BeatTimelineTests PRIVATE -static)
endif()
add_test(NAME BeatTimelineTests COMMAND BeatTimelineTests)
