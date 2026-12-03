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
find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs videoio)

# ---- FFmpeg (copying the original's audio into exports; installed via MSYS2: mingw-w64-ucrt-x86_64-ffmpeg) ----
find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswresample)

# ---- ONNX Runtime (pose models; installed via MSYS2: mingw-w64-ucrt-x86_64-onnxruntime) ----
find_package(onnxruntime CONFIG REQUIRED)

add_executable(Dance_App
    src/main.cpp
    src/VideoPlayer.cpp
    src/FileDialog.cpp
    src/AppPaths.cpp
    src/BeatTimeline.cpp
    src/TimelineWidget.cpp
    src/BlazePoseMath.cpp
    src/PoseEstimator.cpp
    src/PoseExtractor.cpp
    src/PoseOverlay.cpp
    src/MaskDepth.cpp
    src/Mp4Writer.cpp
    src/ScreenRecorder.cpp
    src/VideoExporter.cpp
    src/AudioMux.cpp
    src/VideoAudio.cpp
    src/AudioDecode.cpp
    src/BpmDetector.cpp
    src/Cutout.cpp
    src/CutoutExporter.cpp
    src/PoseTimeline.cpp
    src/DancerCamera.cpp
)

target_include_directories(Dance_App PRIVATE src)

target_compile_definitions(Dance_App PRIVATE
    DANCE_APP_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
    DANCE_APP_MODELS_DIR="${CMAKE_SOURCE_DIR}/models"
)

target_link_libraries(Dance_App PRIVATE
    SFML::Graphics
    SFML::Audio
    ImGui-SFML::ImGui-SFML
    ${OpenCV_LIBS}
    PkgConfig::FFMPEG
    onnxruntime::onnxruntime
)

if(WIN32)
    target_link_libraries(Dance_App PRIVATE comdlg32)
    # Release builds are the downloadable app (tools/package_desktop.ps1): a windowed app with no console
    # behind it. Debug builds keep the console for log output. SFML::Main supplies the WinMain a windowed
    # app starts from, which calls main() as usual.
    set_target_properties(Dance_App PROPERTIES WIN32_EXECUTABLE $<CONFIG:Release>)
    target_link_libraries(Dance_App PRIVATE SFML::Main)
endif()

# Ship the pose models next to the exe so its folder works on its own.
add_custom_command(TARGET Dance_App POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/models $<TARGET_FILE_DIR:Dance_App>/models
    COMMENT "Copying pose models next to Dance_App"
)

# OpenCV and ONNX Runtime are shared libraries, so a fully -static exe isn't possible.
# Instead, copy every DLL an exe needs (OpenCV, FFmpeg, ONNX Runtime, libstdc++, ...) from
# the MSYS2 bin folder next to it. Windows searches the exe's folder first, which matters:
# the old C:\mingw64\bin\libstdc++-6.dll is on PATH, and System32 has its own, older
# onnxruntime.dll (Windows ML) that would otherwise win over MSYS2's.
# The directly linked DLLs are copied first so the dependency scan also finds those copies
# instead of the System32 one.
function(copy_runtime_dlls target)
    if(MINGW)
        get_filename_component(mingw_bin_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        add_custom_command(TARGET ${target} POST_BUILD
            # A target linking no imported DLLs has an empty list: skip the copy then (the scan below
            # still finds what it needs).
            COMMAND ${CMAKE_COMMAND} -E $<IF:$<BOOL:$<TARGET_RUNTIME_DLLS:${target}>>,copy_if_different,true>
                $<TARGET_RUNTIME_DLLS:${target}> $<TARGET_FILE_DIR:${target}>
            COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:${target}>
                -DSEARCH_DIR=${mingw_bin_dir}
                -P ${CMAKE_SOURCE_DIR}/cmake/CopyRuntimeDlls.cmake
            COMMENT "Copying runtime DLLs next to ${target}"
            COMMAND_EXPAND_LISTS
        )
    endif()
endfunction()

copy_runtime_dlls(Dance_App)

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

add_executable(PoseMathTests
    tests/PoseMathTests.cpp
    src/BlazePoseMath.cpp
    src/BeatTimeline.cpp
    src/MaskDepth.cpp
    src/DancerCamera.cpp
)
target_include_directories(PoseMathTests PRIVATE src)
target_link_libraries(PoseMathTests PRIVATE ${OpenCV_LIBS})
copy_runtime_dlls(PoseMathTests)
add_test(NAME PoseMathTests COMMAND PoseMathTests)

# Encodes a few frames with OpenCV's FFmpeg backend and reads them back.
add_executable(Mp4WriterTests
    tests/Mp4WriterTests.cpp
    src/Mp4Writer.cpp
)
target_include_directories(Mp4WriterTests PRIVATE src)
target_link_libraries(Mp4WriterTests PRIVATE ${OpenCV_LIBS})
copy_runtime_dlls(Mp4WriterTests)
add_test(NAME Mp4WriterTests COMMAND Mp4WriterTests)

# Exports a small synthetic video with and without overlays and reads the result back. Renders with
# OpenGL (SFML), so it needs a GPU/driver like the app does.
add_executable(VideoExporterTests
    tests/VideoExporterTests.cpp
    src/VideoExporter.cpp
    src/Cutout.cpp
    src/PoseTimeline.cpp
    src/AudioMux.cpp
    src/Mp4Writer.cpp
    src/PoseOverlay.cpp
    src/MaskDepth.cpp
    src/BlazePoseMath.cpp
    src/BeatTimeline.cpp
)
target_include_directories(VideoExporterTests PRIVATE src)
target_compile_definitions(VideoExporterTests PRIVATE DANCE_APP_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
target_link_libraries(VideoExporterTests PRIVATE SFML::Graphics ${OpenCV_LIBS} PkgConfig::FFMPEG)
copy_runtime_dlls(VideoExporterTests)
add_test(NAME VideoExporterTests COMMAND VideoExporterTests)

# The web server's renderer: same job as VideoExporter, but no SFML, OpenGL or display.
add_executable(HeadlessExporterTests
    tests/HeadlessExporterTests.cpp
    src/headless/HeadlessExporter.cpp
    src/headless/HeadlessRender.cpp
    src/Cutout.cpp
    src/PoseTimeline.cpp
    src/DancerCamera.cpp
    src/CutoutExporter.cpp
    src/AudioMux.cpp
    src/Mp4Writer.cpp
    src/MaskDepth.cpp
    src/BlazePoseMath.cpp
    src/BeatTimeline.cpp
)
target_include_directories(HeadlessExporterTests PRIVATE src)
target_compile_definitions(HeadlessExporterTests PRIVATE DANCE_APP_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
target_link_libraries(HeadlessExporterTests PRIVATE ${OpenCV_LIBS} PkgConfig::FFMPEG)
copy_runtime_dlls(HeadlessExporterTests)
add_test(NAME HeadlessExporterTests COMMAND HeadlessExporterTests)

# Decodes the sample video's audio track (needs no audio device).
add_executable(VideoAudioTests
    tests/VideoAudioTests.cpp
    src/VideoAudio.cpp
    src/AudioDecode.cpp
)
target_include_directories(VideoAudioTests PRIVATE src)
target_compile_definitions(VideoAudioTests PRIVATE DANCE_APP_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
target_link_libraries(VideoAudioTests PRIVATE SFML::Audio ${OpenCV_LIBS} PkgConfig::FFMPEG)
copy_runtime_dlls(VideoAudioTests)
add_test(NAME VideoAudioTests COMMAND VideoAudioTests)

# BPM detection on click tracks, and on the sample video's music when it's there.
add_executable(BpmDetectorTests
    tests/BpmDetectorTests.cpp
    src/BpmDetector.cpp
    src/AudioDecode.cpp
)
target_include_directories(BpmDetectorTests PRIVATE src)
target_compile_definitions(BpmDetectorTests PRIVATE DANCE_APP_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
target_link_libraries(BpmDetectorTests PRIVATE PkgConfig::FFMPEG)
copy_runtime_dlls(BpmDetectorTests)
add_test(NAME BpmDetectorTests COMMAND BpmDetectorTests)

# Runs the real models on the sample video; reports "skipped" if either is missing.
add_executable(PoseEstimatorTests
    tests/PoseEstimatorTests.cpp
    src/PoseEstimator.cpp
    src/BlazePoseMath.cpp
)
target_include_directories(PoseEstimatorTests PRIVATE src)
target_compile_definitions(PoseEstimatorTests PRIVATE
    DANCE_APP_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
    DANCE_APP_MODELS_DIR="${CMAKE_SOURCE_DIR}/models"
)
target_link_libraries(PoseEstimatorTests PRIVATE ${OpenCV_LIBS} opencv_imgcodecs onnxruntime::onnxruntime)
copy_runtime_dlls(PoseEstimatorTests)
add_test(NAME PoseEstimatorTests COMMAND PoseEstimatorTests)
set_tests_properties(PoseEstimatorTests PROPERTIES SKIP_RETURN_CODE 77)

# Runs the extractor's dancer-tracking job on the sample video; reports "skipped" if either is missing.
add_executable(PoseExtractorTests
    tests/PoseExtractorTests.cpp
    src/PoseExtractor.cpp
    src/PoseEstimator.cpp
    src/BlazePoseMath.cpp
    src/BeatTimeline.cpp
)
target_include_directories(PoseExtractorTests PRIVATE src)
target_compile_definitions(PoseExtractorTests PRIVATE
    DANCE_APP_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
    DANCE_APP_MODELS_DIR="${CMAKE_SOURCE_DIR}/models"
)
target_link_libraries(PoseExtractorTests PRIVATE ${OpenCV_LIBS} onnxruntime::onnxruntime)
copy_runtime_dlls(PoseExtractorTests)
add_test(NAME PoseExtractorTests COMMAND PoseExtractorTests)
set_tests_properties(PoseExtractorTests PROPERTIES SKIP_RETURN_CODE 77)
