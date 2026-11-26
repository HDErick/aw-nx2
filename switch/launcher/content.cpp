#include "content.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    constexpr uint32_t kTitleId = 0x41560914;
    constexpr uint32_t kMarketplaceContent = 0x00000002;
    constexpr uint32_t kTitleUpdate = 0x000B0000;

    // A read-only package's layout, as launcher/package.cpp has it: data
    // blocks of 4 KB after a 0xC000-byte header, with a hash table before
    // every 0xAA of them and a second-level one before every 0x70E4.
    constexpr uint32_t kBlock = 0x1000;
    constexpr uint32_t kPerTable = 0xAA;
    constexpr uint32_t kPerLevel1 = 0x70E4;

    uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
    uint32_t Be24(const uint8_t* p) { return uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2]; }
    uint32_t Le24(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16; }

    long Offset(uint32_t block)
    {
        uint32_t tables = 0;
        if (block >= kPerTable) tables += block / kPerTable + 1;
        if (block >= kPerLevel1) tables += block / kPerLevel1 + 1;
        return 0xC000 + long(block + tables) * kBlock;
    }

    struct Package
    {
        uint32_t type = 0;
        std::string name;
        std::vector<std::string> root;
    };

    bool ReadAt(FILE* file, long at, void* into, size_t size)
    {
        return std::fseek(file, at, SEEK_SET) == 0 && std::fread(into, 1, size, file) == size;
    }

    // The header and the file table of one of Advanced Warfare's packages;
    // false for any other file.
    bool Read(const std::string& path, Package& out)
    {
        FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) return false;
        static uint8_t header[kBlock];
        bool ok = ReadAt(file, 0, header, sizeof header) &&
                  (std::memcmp(header, "LIVE", 4) == 0 || std::memcmp(header, "PIRS", 4) == 0) &&
                  Be32(header + 0x360) == kTitleId &&
                  ((Be32(header + 0x340) + 0xFFF) & 0xF000) >> 12 == 0xB;
        if (ok)
        {
            out.type = Be32(header + 0x344);
            // The display names, UTF-16BE, 0x80 bytes a language; English first.
            for (int i = 0; i < 0x40; i++)
            {
                const uint16_t c = uint16_t(header[0x411 + 2 * i] << 8 | header[0x412 + 2 * i]);
                if (!c) break;
                out.name += c >= 0x20 && c < 0x7F ? char(c) : '?';
            }
            const uint32_t blocks = uint32_t(header[0x37C]) | uint32_t(header[0x37D]) << 8;
            uint32_t block = Le24(header + 0x37E);
            static uint8_t table[kBlock];
            for (uint32_t i = 0; ok && i < blocks; i++)
            {
                ok = ReadAt(file, Offset(block), table, sizeof table);
                for (size_t at = 0; ok && at + 0x40 <= sizeof table && table[at]; at += 0x40)
                {
                    const uint8_t flags = table[at + 0x28];
                    const uint16_t parent = uint16_t(table[at + 0x32] << 8 | table[at + 0x33]);
                    if (!(flags & 0x80) && parent == 0xFFFF)
                        out.root.emplace_back(reinterpret_cast<const char*>(&table[at]), flags & 0x3F);
                }
                if (ok && i + 1 < blocks)
                {
                    // The next block of the table: its entry in the hash table.
                    uint8_t entry[0x18];
                    const long at = Offset(block - block % kPerTable) - kBlock + long(block % kPerTable) * 0x18;
                    ok = ReadAt(file, at, entry, sizeof entry);
                    block = Be24(entry + 0x15);
                }
            }
        }
        std::fclose(file);
        return ok;
    }

    // dlc<n>.id or dlccompat<n>.id: n, else 0.
    int Marker(const std::string& name, const char* prefix)
    {
        const size_t length = std::strlen(prefix);
        if (name.size() != length + 4 || name.compare(0, length, prefix) != 0 ||
            name.compare(length + 1, 3, ".id") != 0)
            return 0;
        const char digit = name[length];
        return digit >= '1' && digit <= '9' ? digit - '0' : 0;
    }

    void Walk(const std::string& folder, content::Found& found, int depth)
    {
        if (depth > 6) return;
        DIR* dir = opendir(folder.c_str());
        if (!dir) return;
        while (dirent* entry = readdir(dir))
        {
            if (entry->d_name[0] == '.') continue;
            const std::string path = folder + "/" + entry->d_name;
            struct stat st{};
            if (stat(path.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) { Walk(path, found, depth + 1); continue; }
            if (!S_ISREG(st.st_mode) || st.st_size < 0xD000) continue;
            Package package;
            if (!Read(path, package)) continue;
            found.packages++;
            if (package.type == kTitleUpdate)
            {
                found.titleUpdate = entry->d_name;
                continue;
            }
            if (package.type != kMarketplaceContent) continue;
            for (const std::string& name : package.root)
            {
                if (const int n = Marker(name, "dlccompat"); n >= 1 && n <= 6) found.compatibility[n] = true;
                else if (const int pack = Marker(name, "dlc"))
                {
                    const bool known = std::any_of(found.mapPacks.begin(), found.mapPacks.end(),
                                                   [&](const content::MapPack& p) { return p.number == pack; });
                    if (!known) found.mapPacks.push_back({ pack, package.name });
                }
            }
        }
        closedir(dir);
    }

    bool IsFile(const std::string& path)
    {
        struct stat st{};
        return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
    }
}

int content::Found::MissingCompatibilityPacks() const
{
    int missing = 0;
    for (int n = 1; n <= 6; n++) missing += compatibility[n] ? 0 : 1;
    return missing;
}

content::Found content::Scan(const char* gameFolder, const char* dlcFolder)
{
    Found found;
    found.campaign = IsFile(std::string(gameFolder) + "/default.xex");
    found.multiplayer = IsFile(std::string(gameFolder) + "/default_mp.xex");
    Walk(dlcFolder, found, 0);
    std::sort(found.mapPacks.begin(), found.mapPacks.end(),
              [](const MapPack& a, const MapPack& b) { return a.number < b.number; });
    return found;
}
