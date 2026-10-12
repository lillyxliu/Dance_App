#pragma once

#include <filesystem>

// Folder holding the pose models: `models` next to the exe (the build copies it there, so the
// exe folder works on its own), falling back to the source tree's copy.
std::filesystem::path modelsDir();
