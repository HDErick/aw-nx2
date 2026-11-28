#pragma once
// An Xbox 360 disc image (.iso) on the SD card: its files listed, and copied
// out, as tools/xdvdfs.py does on a computer. The Game Disc's whole and the
// Install Disc's content folder are what the game needs.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace disc
{
    struct File
    {
        std::string path;   // with '/' between its folders
        uint32_t sector = 0;
        uint32_t size = 0;
    };

    struct Image
    {
        std::string error;  // empty for an image that was read
        uint64_t base = 0;  // where its file system starts
        std::vector<File> files;
        uint64_t bytes = 0;
        bool Has(const char* path) const;
        // The Game Disc: the campaign's and multiplayer's executables.
        bool IsGameDisc() const { return Has("default.xex") && Has("default_mp.xex"); }
        // The Install Disc: a content folder of packages.
        bool IsInstallDisc() const;
    };

    Image Read(const std::string& iso);

    // `progress(done, total, file)` now and then; false from it stops.
    using Progress = std::function<bool(uint64_t done, uint64_t total, const std::string& file)>;

    // The files whose path begins with `prefix` (every file for an empty one)
    // to `folder`, the same path under it. A file there already with its size
    // is kept, so a copy that was stopped carries on. "" once all are there,
    // else what went wrong.
    std::string Extract(const std::string& iso, const Image& image, const std::string& folder,
                        const std::string& prefix, const Progress& progress);
}
