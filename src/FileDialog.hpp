#pragma once

#include <SFML/Window/WindowHandle.hpp>

#include <optional>
#include <string>

// Shows the native "Open File" dialog filtered to video files.
// Returns the chosen path as UTF-8, or nullopt if the user cancelled.
std::optional<std::string> openVideoFileDialog(sf::WindowHandle owner);

// Shows the native "Save As" dialog for an MP4 file, with `defaultName` (UTF-8) filled in and `title` (UTF-8)
// in its title bar. Returns the chosen path as UTF-8 (ending in .mp4), or nullopt if the user cancelled.
std::optional<std::string> saveVideoFileDialog(sf::WindowHandle owner, const std::string& defaultName,
                                               const std::string& title = "Save Video As");
