//
//  lastfm_stats.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <functional>
#include <string>
#include <vector>

struct LastfmStatsRow
{
    std::string text;
    std::string value;
    std::string url;
    std::string rank;
};

constexpr const char* LASTFM_STATS_TABS[][4] = {{"Overview", "", "", ""},
                                                {"Artists", "#", "Artist", "Plays"},
                                                {"Albums", "#", "Album", "Plays"},
                                                {"Tracks", "#", "Track", "Plays"}};
constexpr const char* LASTFM_STATS_PERIODS[][2] = {{"7day", "Last 7 days"},       {"1month", "Last month"},
                                                   {"3month", "Last 3 months"},   {"6month", "Last 6 months"},
                                                   {"12month", "Last 12 months"}, {"overall", "All time"}};
constexpr const char* LASTFM_STATS_CREDIT[] = {"Powered by AudioScrobbler and Last.fm", "https://www.last.fm"};

std::vector<LastfmStatsRow> lastfmStatsRows(int tab, int period, std::function<void()> onChange);
void lastfmStatsClear();
void lastfmShowStatsWindow();
