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

namespace
{
std::string toUtf8(const wchar_t* text)
{
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string utf8(size - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8.data(), size, nullptr, nullptr);
    return utf8;
}
}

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
    return toUtf8(fileName);
}

std::optional<std::string> saveVideoFileDialog(sf::WindowHandle owner, const std::string& defaultName,
                                               const std::string& title)
{
    wchar_t fileName[MAX_PATH] = L"";
    if (MultiByteToWideChar(CP_UTF8, 0, defaultName.c_str(), -1, fileName, MAX_PATH) == 0)
        fileName[0] = L'\0'; // too long for the buffer: start with no name rather than a cut-off one
    wchar_t titleText[128] = L"";
    if (MultiByteToWideChar(CP_UTF8, 0, title.c_str(), -1, titleText, 128) == 0)
        titleText[0] = L'\0'; // the dialog falls back to its default title

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"MP4 Video (*.mp4)\0*.mp4\0";
    ofn.lpstrDefExt = L"mp4";
    ofn.lpstrFile = fileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = titleText[0] ? titleText : nullptr;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (!GetSaveFileNameW(&ofn))
        return std::nullopt;
    return toUtf8(fileName);
}

#else

std::optional<std::string> openVideoFileDialog(sf::WindowHandle)
{
    return std::nullopt; // TODO: native dialog on other platforms
}

std::optional<std::string> saveVideoFileDialog(sf::WindowHandle, const std::string&, const std::string&)
{
    return std::nullopt; // TODO: native dialog on other platforms
}

#endif
