#pragma once

#include <cstdio>
#include <string>

// Formats seconds as m:ss.t (or m:ss.ttt with millis = true).
inline std::string formatTime(double seconds, bool millis = false)
{
    if (seconds < 0.0)
        seconds = 0.0;
    const int total = static_cast<int>(seconds);
    const double frac = seconds - total;
    char buf[32];
    if (millis)
        std::snprintf(buf, sizeof(buf), "%d:%02d.%03d", total / 60, total % 60, static_cast<int>(frac * 1000));
    else
        std::snprintf(buf, sizeof(buf), "%d:%02d.%d", total / 60, total % 60, static_cast<int>(frac * 10));
    return buf;
}
