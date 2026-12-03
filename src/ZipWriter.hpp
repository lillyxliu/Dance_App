#pragma once

// Builds a .zip archive in memory. Files are stored as they are, not compressed: it's for bundling files
// that are already compressed (the cutout PNGs), so compressing again would only cost time. No library
// needed, so the web server and the desktop app can both use it.

#include <string>
#include <vector>

struct ZipEntry
{
    std::string name;  // path inside the archive, UTF-8, with '/' between folders
    std::string bytes; // the file's contents
};

// The whole archive. Fine for archives well under 4 GB (no ZIP64).
std::string makeZip(const std::vector<ZipEntry>& entries);
