//
//  scrobble_stats.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "scrobble_stats.h"
#include "scrobble_pipeline.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

static std::tm localTime(std::time_t time)
{
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &time);
#else
    localtime_r(&time, &local);
#endif
    return local;
}

static std::string date(std::time_t time, const char* format)
{
    const std::tm local = localTime(time);
    char out[32] = {};
    std::strftime(out, sizeof(out), format, &local);
    return out;
}

static std::string count(long long value)
{
    return value < 0 ? "n/a" : std::to_string(value);
}

static std::string label(const std::string& artist, const std::string& title)
{
    return artist.empty() ? title : artist + " - " + title;
}

ScrobbleStats::ScrobbleStats(const char* name, std::vector<Period> periods, const char* credit, const char* creditUrl)
    : name(name), periods(std::move(periods)), credit(credit), creditUrl(creditUrl)
{
}

abort_callback_impl& ScrobbleStats::aborter()
{
    static abort_callback_impl abort;
    return abort;
}

std::string ScrobbleStats::text(const JsonValue& node, const char* path)
{
    std::string out;
    if (const JsonValue* value = node.at(path))
        value->asString(out);
    return out;
}

long long ScrobbleStats::number(const JsonValue& node, const char* path)
{
    const JsonValue* value = node.at(path);
    if (value && value->type == JsonValue::Type::Number)
        return static_cast<long long>(value->number);
    return std::atoll(text(node, path).c_str());
}

std::vector<const ScrobbleStats::JsonValue*> ScrobbleStats::list(const JsonValue& root, const char* path)
{
    std::vector<const JsonValue*> out;
    const JsonValue* node = root.at(path);
    if (node && node->isObject())
        out.push_back(node);
    else if (node && node->type == JsonValue::Type::Array)
        for (const JsonValue& item : node->items)
            out.push_back(&item);
    return out;
}

long long ScrobbleStats::midnight(std::time_t now, int years, int days)
{
    std::tm local = localTime(now);
    local.tm_year += years;
    local.tm_mday += days;
    local.tm_hour = local.tm_min = local.tm_sec = 0;
    local.tm_isdst = -1;
    return std::mktime(&local);
}

std::vector<StatsRow> ScrobbleStats::overviewRows(const std::string& user, const Overview& overview,
                                                  std::time_t now) const
{
    const long long days = std::max<long long>((now - overview.since) / 86400, 1);
    char perTrack[32] = "n/a";
    if (overview.tracks >= 0)
        std::snprintf(perTrack, sizeof(perTrack), "%.1f",
                      double(overview.plays) / double(std::max<long long>(overview.tracks, 1)));

    std::vector<StatsRow> rows = {{"User", user},
                                  {"Scrobbling since", overview.since ? date(overview.since, "%Y-%m-%d") : "n/a"},
                                  {"Scrobbles", count(overview.plays)},
                                  {"Artists", count(overview.artists)},
                                  {"Albums", count(overview.albums)},
                                  {"Tracks", count(overview.tracks)},
                                  {"Average per day", count(overview.plays / days)},
                                  {"Plays per track", perTrack},
                                  {"Eddington number", count(overview.eddington)},
                                  {"Loved tracks", count(overview.loved)},
                                  {"Played today", count(overview.today)},
                                  {"Played this day last year", count(overview.dayLastYear)},
                                  {"Played last 7 days", count(overview.week)}};
    if (overview.week)
    {
        const long long step = overview.plays < 10000 ? 1000 : 10000;
        const long long left = step - overview.plays % step;
        const long long eta = (left * 7 + overview.week - 1) / overview.week;
        rows.push_back({"Next milestone (" + std::to_string(overview.plays + left) + ")",
                        std::to_string(eta) + (eta == 1 ? " day" : " days")});
    }
    if (overview.calculated)
        rows.push_back({"Artists, albums and tracks as of", date(overview.calculated, "%Y-%m-%d")});
    if (overview.artists < 0)
    {
        std::erase_if(rows, [](const StatsRow& row) { return row.value == "n/a"; });
        rows.push_back({name + " has no all-time statistics yet."});
    }
    rows.push_back({});
    for (const Entry& play : overview.recent)
        rows.push_back(
            {label(play.artist, play.title), play.time ? date(play.time, "%Y-%m-%d %H:%M") : "now playing", play.url});
    return rows;
}

std::vector<StatsRow> ScrobbleStats::topRows(const Top& top) const
{
    if (top.entries.empty())
        return {{"No scrobbles in this period."}};

    std::vector<StatsRow> rows;
    for (const Entry& entry : top.entries)
        rows.push_back({label(entry.artist, entry.title), std::to_string(entry.plays), entry.url,
                        std::to_string(rows.size() + 1)});
    if (top.calculated)
        rows.push_back({"Calculated by " + name, date(top.calculated, "%Y-%m-%d")});
    return rows;
}

std::vector<StatsRow> ScrobbleStats::load(int tab, int period, const std::string& user)
{
    const std::time_t now = std::time(nullptr);
    try
    {
        if (now < retryAfter)
            throw RateLimited();
        return tab ? topRows(fetchTop(user, tab, periods[period].id))
                   : overviewRows(user, fetchOverview(user, now), now);
    }
    catch (const RateLimited&)
    {
        if (now >= retryAfter)
            retryAfter = now + ScrobbleQueue::drainCooldown().count();
        return {{name + " rate limit reached. Try again later."}};
    }
    catch (const std::exception& e)
    {
        return {{e.what()}};
    }
}

std::vector<StatsRow> ScrobbleStats::rows(int tab, int period, std::function<void()> onChange)
{
    if (tab < 0 || tab >= (int)std::size(STATS_TABS) || (tab && (period < 0 || period >= (int)periods.size())))
        return {};

    const std::string user = this->user();
    if (user.empty())
        return {{"Not logged in to " + name + "."}};

    std::lock_guard<std::mutex> lock(mutex);
    if (user != cacheUser)
    {
        cache.clear();
        cacheUser = user;
    }
    const std::pair<int, int> key(tab, tab ? period : 0);
    const auto it = cache.find(key);
    std::vector<StatsRow> out = it == cache.end() ? std::vector<StatsRow>{{"Loading..."}} : it->second;
    if (it == cache.end() && !busy && !aborter().is_aborting())
    {
        busy = true;
        if (task.joinable())
            task.join();
        task = std::thread(
            [this, tab, period, onChange, user, key]
            {
                std::vector<StatsRow> result = load(tab, period, user);
                if (aborter().is_aborting())
                    return;
                std::lock_guard<std::mutex> lock(mutex);
                if (user == cacheUser)
                    cache[key] = std::move(result);
                busy = false;
                fb2k::inMainThread(onChange);
            });
    }
    ScrobblePipeline* scrobbler = tab ? nullptr : pipeline();
    if (scrobbler)
    {
        const auto pending = scrobbler->pendingScrobbles();
        const int more = std::max<int>((int)pending.size() - 10, 0);
        out.push_back({});
        out.push_back({"Pending scrobbles", std::to_string(pending.size())});
        for (auto it = pending.rbegin(); it != pending.rend() - more; ++it)
            out.push_back({it->artist + " - " + it->title, date(it->startTimestamp, "%Y-%m-%d %H:%M"),
                           trackUrl(it->artist, it->title, it->mbid)});
        if (more)
            out.push_back({"and " + std::to_string(more) + " more"});
    }
    return out;
}

void ScrobbleStats::clear()
{
    std::lock_guard<std::mutex> lock(mutex);
    cache.clear();
}

void ScrobbleStats::on_quit()
{
    aborter().set();
    if (task.joinable())
        task.join();
}
