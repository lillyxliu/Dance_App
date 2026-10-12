#include "AppPaths.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <string>

namespace
{
std::filesystem::path executableDir()
{
#ifdef _WIN32
    std::wstring buffer(MAX_PATH, L'\0');
    DWORD length = 0;
    while ((length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()))) == buffer.size())
        buffer.resize(buffer.size() * 2);
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
#else
    return std::filesystem::current_path();
#endif
}
}

std::filesystem::path modelsDir()
{
    const std::filesystem::path besideExe = executableDir() / "models";
    if (std::filesystem::exists(besideExe / "pose_detection.onnx"))
        return besideExe;
    return DANCE_APP_MODELS_DIR;
}
