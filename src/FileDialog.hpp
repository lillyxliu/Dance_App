#pragma once

#include <SFML/Window/WindowHandle.hpp>

#include <optional>
#include <string>

// Shows the native "Open File" dialog filtered to video files.
// Returns the chosen path as UTF-8, or nullopt if the user cancelled.
std::optional<std::string> openVideoFileDialog(sf::WindowHandle owner);
