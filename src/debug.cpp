//
//  debug.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "debug.h"
#include "settings.h"

namespace
{
int logLevelFromConsoleChoice(int choice)
{
    return (choice == foo_scrobbler::settings::ConsoleNone)    ? static_cast<int>(FsLogLevel::OFF)
           : (choice == foo_scrobbler::settings::ConsoleBasic) ? static_cast<int>(FsLogLevel::INFO)
                                                               : static_cast<int>(FsLogLevel::DEBUG_LOG);
}
} // namespace

std::atomic<int> fsLogLevel{static_cast<int>(FsLogLevel::INFO)};

void setLogLevelFromConsoleChoice(int choice)
{
    fsLogLevel.store(logLevelFromConsoleChoice(choice), std::memory_order_relaxed);
}

void syncLogLevelFromPrefs()
{
    setLogLevelFromConsoleChoice(foo_scrobbler::settings::consoleLevel());
}
