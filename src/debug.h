//
//  debug.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <atomic>

#include <foobar2000/SDK/foobar2000.h>

enum class FsLogLevel : int
{
    OFF = 0,
    INFO = 1,
    DEBUG_LOG = 2
};

extern std::atomic<int> fsLogLevel;

void setLogLevelFromConsoleChoice(int choice);
void syncLogLevelFromPrefs();

#define FS_INFO(expr)                                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        if (fsLogLevel.load(std::memory_order_relaxed) >= static_cast<int>(FsLogLevel::INFO))                          \
        {                                                                                                              \
            console::formatter fs_f;                                                                                   \
            fs_f << "foo_scrobbler: " << expr;                                                                         \
        }                                                                                                              \
    } while (0)

#define FS_DEBUG(expr)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        if (fsLogLevel.load(std::memory_order_relaxed) >= static_cast<int>(FsLogLevel::DEBUG_LOG))                     \
        {                                                                                                              \
            console::formatter f;                                                                                      \
            f << "foo_scrobbler: " << expr;                                                                            \
        }                                                                                                              \
    } while (0)
