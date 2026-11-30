#include "ZipWriter.hpp"

#include <array>
#include <cstdint>

namespace
{
std::uint32_t crc32(const std::string& data)
{
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const unsigned char byte : data)
        crc = table[(crc ^ byte) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

void put16(std::string& out, std::uint32_t v)
{
    out.push_back(static_cast<char>(v & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
}
void put32(std::string& out, std::uint32_t v)
{
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

constexpr std::uint32_t kUtf8Names = 1u << 11; // general-purpose flag: names are UTF-8
constexpr std::uint32_t kDosDate = (2026 - 1980) << 9 | 1 << 5 | 1; // a fixed date (the format needs one)
}

std::string makeZip(const std::vector<ZipEntry>& entries)
{
    std::string out, directory;
    for (const ZipEntry& e : entries)
    {
        const std::uint32_t crc = crc32(e.bytes);
        const auto size = static_cast<std::uint32_t>(e.bytes.size());
        const auto offset = static_cast<std::uint32_t>(out.size());

        // Local file header, then the data.
        put32(out, 0x04034b50);
        put16(out, 20);            // version needed
        put16(out, kUtf8Names);
        put16(out, 0);             // stored
        put16(out, 0);             // time
        put16(out, kDosDate);
        put32(out, crc);
        put32(out, size);          // compressed size
        put32(out, size);          // uncompressed size
        put16(out, static_cast<std::uint32_t>(e.name.size()));
        put16(out, 0);             // extra field length
        out += e.name;
        out += e.bytes;

        // Its central directory entry.
        put32(directory, 0x02014b50);
        put16(directory, 20);      // made by
        put16(directory, 20);      // version needed
        put16(directory, kUtf8Names);
        put16(directory, 0);
        put16(directory, 0);
        put16(directory, kDosDate);
        put32(directory, crc);
        put32(directory, size);
        put32(directory, size);
        put16(directory, static_cast<std::uint32_t>(e.name.size()));
        put16(directory, 0);       // extra
        put16(directory, 0);       // comment
        put16(directory, 0);       // disk
        put16(directory, 0);       // internal attributes
        put32(directory, 0);       // external attributes
        put32(directory, offset);
        directory += e.name;
    }

    const auto directoryOffset = static_cast<std::uint32_t>(out.size());
    out += directory;
    put32(out, 0x06054b50);        // end of central directory
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put32(out, static_cast<std::uint32_t>(directory.size()));
    put32(out, directoryOffset);
    put16(out, 0);                 // comment length
    return out;
}
