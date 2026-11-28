#pragma once
// What a bug report needs from the console, in sdmc:/aw-nx/report.txt: the
// versions, how the launcher was started, what is on the SD card, the
// settings without the relay password, and the ends of the logs.
#include "content.h"

#include <cstdint>
#include <string>
#include <vector>

namespace report
{
    struct Console
    {
        std::string firmware;       // "18.1.0"
        std::string atmosphere;     // "1.8.0", empty without it
        std::string model;          // "OLED"
        bool application = false;   // started as a game (holding R), not from the album
        uint64_t memory = 0;        // bytes this process may use
    };

    Console Read();

    // Writes sdmc:/aw-nx/report.txt; "" once written, else what went wrong.
    std::string Write(const Console& console, const content::Found& found, const std::vector<std::string>& env);
}
