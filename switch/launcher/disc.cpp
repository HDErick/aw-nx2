#include "disc.h"

#include <strings.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>

namespace
{
    constexpr uint64_t kSector = 2048;
    constexpr char kMagic[] = "MICROSOFT*XBOX*MEDIA";
    constexpr size_t kMagicLength = sizeof kMagic - 1;
    // Where the file system starts: an original Xbox disc, then the 360's
    // XGD2 and XGD3 game partitions, and the offsets of some rips.
    constexpr uint64_t kBases[] = { 0x0, 0xFD90000, 0x2080000, 0x18300000, 0x18310000 };

    uint16_t Le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
    uint32_t Le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

    bool ReadAt(FILE* file, uint64_t at, void* into, size_t size)
    {
        return fseeko(file, off_t(at), SEEK_SET) == 0 && std::fread(into, 1, size, file) == size;
    }

    uint64_t SizeOf(FILE* file)
    {
        if (fseeko(file, 0, SEEK_END) != 0) return 0;
        return uint64_t(ftello(file));
    }

    void MakeFolders(const std::string& path)
    {
        for (size_t at = path.find('/', path.find(":/") + 2); at != std::string::npos; at = path.find('/', at + 1))
            mkdir(path.substr(0, at).c_str(), 0777);
    }

    bool StartsWith(const std::string& text, const std::string& prefix)
    {
        return text.size() >= prefix.size() && strncasecmp(text.c_str(), prefix.c_str(), prefix.size()) == 0;
    }
}

bool disc::Image::Has(const char* path) const
{
    return std::any_of(files.begin(), files.end(), [&](const File& f) { return strcasecmp(f.path.c_str(), path) == 0; });
}

bool disc::Image::IsInstallDisc() const
{
    return std::any_of(files.begin(), files.end(), [](const File& f) { return StartsWith(f.path, "content/"); });
}

disc::Image disc::Read(const std::string& iso)
{
    Image image;
    std::unique_ptr<FILE, int (*)(FILE*)> file(std::fopen(iso.c_str(), "rb"), std::fclose);
    if (!file)
    {
        image.error = "could not be opened";
        return image;
    }
    const uint64_t size = SizeOf(file.get());
    uint8_t descriptor[kSector];
    bool found = false;
    for (const uint64_t base : kBases)
    {
        if (base + 33 * kSector > size) continue;
        if (ReadAt(file.get(), base + 32 * kSector, descriptor, sizeof descriptor) &&
            std::memcmp(descriptor, kMagic, kMagicLength) == 0 &&
            std::memcmp(descriptor + 0x7EC, kMagic, kMagicLength) == 0)
        {
            image.base = base;
            found = true;
            break;
        }
    }
    if (!found)
    {
        image.error = "is not an Xbox 360 disc image";
        return image;
    }

    struct Folder
    {
        uint32_t sector, size;
        std::string path;
    };
    std::vector<Folder> folders{ { Le32(descriptor + 0x14), Le32(descriptor + 0x18), "" } };
    std::set<uint32_t> seen;
    while (!folders.empty())
    {
        const Folder folder = folders.back();
        folders.pop_back();
        if (folder.size == 0 || folder.size > (64u << 20) || !seen.insert(folder.sector).second) continue;
        if (image.base + uint64_t(folder.sector) * kSector + folder.size > size)
        {
            image.error = "is cut short: copy it again";
            return image;
        }
        std::vector<uint8_t> table(folder.size);
        if (!ReadAt(file.get(), image.base + uint64_t(folder.sector) * kSector, table.data(), table.size()))
        {
            image.error = "could not be read";
            return image;
        }
        // A binary tree of entries, each at a multiple of four bytes: left and
        // right (in fours), sector, size, attributes, the name's length, the name.
        std::vector<uint32_t> nodes{ 0 };
        std::set<uint32_t> visited;
        while (!nodes.empty())
        {
            const uint32_t node = nodes.back();
            nodes.pop_back();
            const size_t at = size_t(node) * 4;
            if (!visited.insert(node).second || at + 14 > table.size()) continue;
            const uint8_t* e = &table[at];
            const uint16_t left = Le16(e), right = Le16(e + 2);
            if (left == 0xFFFF) continue;
            const uint8_t length = e[13];
            if (at + 14 + length > table.size()) continue;
            if (left) nodes.push_back(left);
            if (right) nodes.push_back(right);
            std::string name(reinterpret_cast<const char*>(e + 14), length);
            if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != std::string::npos)
                continue;
            const std::string path = folder.path + name;
            if (e[12] & 0x10) folders.push_back({ Le32(e + 4), Le32(e + 8), path + "/" });
            else if (!StartsWith(path, "$SystemUpdate"))
            {
                image.files.push_back({ path, Le32(e + 4), Le32(e + 8) });
                image.bytes += Le32(e + 8);
            }
        }
    }
    std::sort(image.files.begin(), image.files.end(), [](const File& a, const File& b) { return a.path < b.path; });
    return image;
}

std::string disc::Extract(const std::string& iso, const Image& image, const std::string& folder,
                          const std::string& prefix, const Progress& progress)
{
    std::unique_ptr<FILE, int (*)(FILE*)> in(std::fopen(iso.c_str(), "rb"), std::fclose);
    if (!in) return iso + " could not be opened";
    const uint64_t size = SizeOf(in.get());
    uint64_t total = 0, done = 0;
    for (const File& f : image.files)
        if (StartsWith(f.path, prefix)) total += f.size;

    constexpr size_t kChunk = 4u << 20;
    std::unique_ptr<uint8_t[]> buffer(new uint8_t[kChunk]);
    for (const File& f : image.files)
    {
        if (!StartsWith(f.path, prefix)) continue;
        const std::string out = folder + "/" + f.path;
        struct stat st{};
        if (stat(out.c_str(), &st) == 0 && uint64_t(st.st_size) == f.size)
        {
            done += f.size;
            if (!progress(done, total, f.path)) return "stopped";
            continue;
        }
        const uint64_t start = image.base + uint64_t(f.sector) * kSector;
        if (start + f.size > size) return iso + " is cut short: copy it again";
        MakeFolders(out);
        const std::string part = out + ".part";
        FILE* file = std::fopen(part.c_str(), "wb");
        if (!file) return out + " could not be written";
        bool ok = fseeko(in.get(), off_t(start), SEEK_SET) == 0;
        uint64_t left = f.size;
        while (ok && left)
        {
            const size_t take = size_t(std::min<uint64_t>(left, kChunk));
            ok = std::fread(buffer.get(), 1, take, in.get()) == take && std::fwrite(buffer.get(), 1, take, file) == take;
            left -= take;
            done += take;
            if (ok && !progress(done, total, f.path))
            {
                std::fclose(file);
                std::remove(part.c_str());
                return "stopped";
            }
        }
        ok = std::fclose(file) == 0 && ok;
        std::remove(out.c_str());
        if (!ok || std::rename(part.c_str(), out.c_str()) != 0)
        {
            std::remove(part.c_str());
            return out + " could not be written: is the SD card full?";
        }
    }
    return "";
}
