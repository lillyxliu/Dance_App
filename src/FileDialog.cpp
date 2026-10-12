#include "FileDialog.hpp"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>

std::optional<std::string> openVideoFileDialog(sf::WindowHandle owner)
{
    wchar_t fileName[MAX_PATH] = L"";

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Video Files (*.mp4;*.mov;*.avi;*.mkv;*.webm)\0*.mp4;*.mov;*.avi;*.mkv;*.webm\0"
                      L"All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Open Dance Video";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (!GetOpenFileNameW(&ofn))
        return std::nullopt;

    const int size = WideCharToMultiByte(CP_UTF8, 0, fileName, -1, nullptr, 0, nullptr, nullptr);
    std::string utf8(size - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, fileName, -1, utf8.data(), size, nullptr, nullptr);
    return utf8;
}

#else

std::optional<std::string> openVideoFileDialog(sf::WindowHandle)
{
    return std::nullopt; // TODO: native dialog on other platforms
}

#endif
