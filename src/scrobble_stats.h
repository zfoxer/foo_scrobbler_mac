//
//  scrobble_stats.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "util.h"

class ScrobblePipeline;

struct StatsRow
{
    std::string text;
    std::string value;
    std::string url;
    std::string rank;
};

constexpr const char* STATS_TABS[][4] = {{"Overview", "", "", ""},
                                         {"Artists", "#", "Artist", "Plays"},
                                         {"Albums", "#", "Album", "Plays"},
                                         {"Tracks", "#", "Track", "Plays"}};

class ScrobbleStats : public initquit
{
  public:
    struct Period
    {
        const char* id;
        const char* label;
    };

    const std::string name;
    const std::vector<Period> periods;
    const char* const credit;
    const char* const creditUrl;

    virtual std::string user() const = 0;

    std::vector<StatsRow> rows(int tab, int period, std::function<void()> onChange);
    void clear();
    void on_quit() override;

  protected:
    using JsonValue = foo_scrobbler::util::json::Value;

    struct RateLimited
    {
    };

    struct Entry
    {
        std::string artist;
        std::string title;
        std::string url;
        long long plays = 0;
        long long time = 0;
    };

    struct Top
    {
        std::vector<Entry> entries;
        std::time_t calculated = 0;
    };

    struct Overview
    {
        long long since = 0;
        long long plays = 0;
        long long artists = 0;
        long long albums = 0;
        long long tracks = 0;
        long long eddington = 0;
        long long loved = 0;
        long long today = 0;
        long long dayLastYear = 0;
        long long week = 0;
        std::vector<Entry> recent;
        std::time_t calculated = 0;
    };

    ScrobbleStats(const char* name, std::vector<Period> periods, const char* credit, const char* creditUrl);

    virtual ScrobblePipeline* pipeline() const = 0;
    virtual std::string trackUrl(const std::string& artist, const std::string& title,
                                 const std::string& mbid) const = 0;
    virtual Overview fetchOverview(const std::string& user, std::time_t now) = 0;
    virtual Top fetchTop(const std::string& user, int tab, const char* period) = 0;

    static abort_callback_impl& aborter();
    static std::string text(const JsonValue& node, const char* path);
    static long long number(const JsonValue& node, const char* path);
    static std::vector<const JsonValue*> list(const JsonValue& root, const char* path);
    static long long midnight(std::time_t now, int years, int days);

  private:
    std::vector<StatsRow> load(int tab, int period, const std::string& user);
    std::vector<StatsRow> overviewRows(const std::string& user, const Overview& overview, std::time_t now) const;
    std::vector<StatsRow> topRows(const Top& top) const;

    std::mutex mutex;
    std::map<std::pair<int, int>, std::vector<StatsRow>> cache;
    std::string cacheUser;
    bool busy = false;
    std::thread task;
    std::time_t retryAfter = 0;
};

void showStatsWindow(ScrobbleStats& stats);
