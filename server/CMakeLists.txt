# The web server: a headless HTTP service around the exporter. It doesn't use SFML, ImGui or a display,
# so it builds on its own:  cmake -S server -B build/server  then  cmake --build build/server
cmake_minimum_required(VERSION 3.20)

project(DanceServer CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# ---- HTTP server and JSON (both header-only) ----
FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.18.1
)
FetchContent_Declare(
    json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
)
set(HTTPLIB_COMPILE OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(httplib json)

# ---- OpenCV, FFmpeg: the same libraries the desktop app uses ----
find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs videoio)
find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswresample)
find_package(Threads REQUIRED)

# ---- ONNX Runtime: runs the BlazePose models (the same library the desktop app uses) ----
find_package(onnxruntime CONFIG REQUIRED)

add_executable(DanceServer
    main.cpp
    JobService.cpp
    ../src/headless/HeadlessExporter.cpp
    ../src/headless/HeadlessRender.cpp
    ../src/AudioMux.cpp
    ../src/Mp4Writer.cpp
    ../src/MaskDepth.cpp
    ../src/BlazePoseMath.cpp
    ../src/BeatTimeline.cpp
    ../src/PoseEstimator.cpp
    ../src/PoseExtractor.cpp
    ../src/AudioDecode.cpp
    ../src/BpmDetector.cpp
    ../src/Cutout.cpp
    ../src/CutoutExporter.cpp
    ../src/DancerCamera.cpp
    ../src/PoseTimeline.cpp
    ../src/ZipWriter.cpp
)
target_include_directories(DanceServer PRIVATE ../src)
target_link_libraries(DanceServer PRIVATE
    httplib::httplib
    nlohmann_json::nlohmann_json
    ${OpenCV_LIBS}
    PkgConfig::FFMPEG
    onnxruntime::onnxruntime
    Threads::Threads
)
if(WIN32)
    target_link_libraries(DanceServer PRIVATE ws2_32)
endif()

# Windows looks in the exe's folder, then System32 (which has an older onnxruntime.dll), and only then
# PATH. Copy the runtime DLLs next to the exe so the MSYS2 versions are the ones that load. This is the
# same step the desktop app uses (see ../cmake/CopyRuntimeDlls.cmake).
if(MINGW)
    get_filename_component(mingw_bin_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    add_custom_command(TARGET DanceServer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:DanceServer> $<TARGET_FILE_DIR:DanceServer>
        COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:DanceServer>
            -DSEARCH_DIR=${mingw_bin_dir}
            -P ${CMAKE_SOURCE_DIR}/../cmake/CopyRuntimeDlls.cmake
        COMMENT "Copying runtime DLLs next to DanceServer"
        COMMAND_EXPAND_LISTS
    )
endif()
