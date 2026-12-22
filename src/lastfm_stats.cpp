//
//  lastfm_stats.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_stats.h"
#include "lastfm_core.h"
#include "lastfm_state.h"
#include "util.h"

#include <foobar2000/SDK/foobar2000.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <mutex>
#include <thread>

namespace
{
using JsonValue = foo_scrobbler::util::json::Value;

static const char* const TOP_METHODS[][2] = {{"user.getTopArtists", "topartists.artist"},
                                             {"user.getTopAlbums", "topalbums.album"},
                                             {"user.getTopTracks", "toptracks.track"}};

static std::mutex statsMutex;
static std::map<int, std::vector<LastfmStatsRow>> cache;
static std::string cacheUser;
static bool busy = false;
static std::thread task;
static bool proRequired = false;
static std::time_t retryAfter = 0;

static abort_callback_impl& taskAbort()
{
    static abort_callback_impl abort;
    return abort;
}

static int key(int tab, int period)
{
    return tab ? tab * 8 + period : 0;
}

static std::string text(const JsonValue& node, const char* path)
{
    std::string out;
    if (const JsonValue* value = node.at(path))
        value->asString(out);
    return out;
}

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

static std::string midnight(std::time_t now, int years, int days)
{
    std::tm local = localTime(now);
    local.tm_year += years;
    local.tm_mday += days;
    local.tm_hour = local.tm_min = local.tm_sec = 0;
    local.tm_isdst = -1;
    return std::to_string(std::mktime(&local));
}

static std::string urlPart(const std::string& value)
{
    std::string out;
    for (const char c : value)
        out += c == ' ' ? "+" : c == '+' ? "%252B" : foo_scrobbler::util::urlEncode({c});
    return out;
}

static std::vector<const JsonValue*> list(const JsonValue& root, const char* path)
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

static int call(const std::string& user, const std::string& query, JsonValue& root, std::string& message)
{
    pfc::string8 body;
    if (!LastfmCore::instance().client().get("&user=" + foo_scrobbler::util::urlEncode(user) + query, body,
                                             taskAbort()) ||
        !foo_scrobbler::util::json::parse(body.c_str(), root))
    {
        message = "Could not reach Last.fm.";
        return -1;
    }

    int code = 0;
    const JsonValue* error = root.at("error");
    if (error && error->asInt(code))
        message = "Last.fm error " + std::to_string(code) + ": " + text(root, "message");
    return code;
}

static std::vector<LastfmStatsRow> fetch(int tab, int period, const std::string& user)
{
    const std::time_t now = std::time(nullptr);
    std::vector<LastfmStatsRow> rows;
    std::string message;
    JsonValue root;

    long long plays = 0;
    int code = proRequired ? 33 : now < retryAfter ? 29 : 0;
    if (!code && !tab)
    {
        code = call(user, "&method=user.getInfo", root, message);
        if (!code)
        {
            const long long since = std::atoll(text(root, "user.registered.unixtime").c_str());
            const long long days = std::max<long long>((now - since) / 86400, 1);
            plays = std::atoll(text(root, "user.playcount").c_str());
            const long long tracks = std::max<long long>(std::atoll(text(root, "user.track_count").c_str()), 1);
            char perTrack[32] = {};
            std::snprintf(perTrack, sizeof(perTrack), "%.1f", double(plays) / double(tracks));
            rows = {{"User", text(root, "user.name")},
                    {"Scrobbling since", date(since, "%Y-%m-%d")},
                    {"Scrobbles", text(root, "user.playcount")},
                    {"Artists", text(root, "user.artist_count")},
                    {"Albums", text(root, "user.album_count")},
                    {"Tracks", text(root, "user.track_count")},
                    {"Average per day", std::to_string(plays / days)},
                    {"Plays per track", perTrack}};
            long long eddington = 0, pages = 1;
            for (int page = 1; !code && page <= pages; ++page)
            {
                code = call(user, "&method=user.getTopArtists&limit=200&page=" + std::to_string(page), root, message);
                pages = std::atoll(text(root, "topartists.@attr.totalPages").c_str());
                for (const JsonValue* artist : list(root, "topartists.artist"))
                    if (std::atoll(text(*artist, "playcount").c_str()) > eddington)
                        ++eddington;
                    else
                        pages = 0;
            }
            rows.push_back({"Eddington number", std::to_string(eddington)});
        }
        if (!code)
            code = call(user, "&method=user.getLovedTracks&limit=1", root, message);
        if (!code)
        {
            rows.push_back({"Loved tracks", text(root, "lovedtracks.@attr.total")});
            code = call(user, "&method=user.getRecentTracks&limit=1&from=" + midnight(now, 0, 0), root, message);
        }
        if (!code)
        {
            rows.push_back({"Played today", text(root, "recenttracks.@attr.total")});
            code = call(user,
                        "&method=user.getRecentTracks&limit=1&from=" + midnight(now, -1, 0) +
                            "&to=" + midnight(now, -1, 1),
                        root, message);
        }
        if (!code)
        {
            rows.push_back({"Played this day last year", text(root, "recenttracks.@attr.total")});
            code = call(user, "&method=user.getRecentTracks&limit=10&from=" + std::to_string(now - 7 * 86400), root,
                        message);
        }
        if (!code)
        {
            rows.push_back({"Played last 7 days", text(root, "recenttracks.@attr.total")});
            const long long week = std::atoll(rows.back().value.c_str());
            const long long step = plays < 10000 ? 1000 : 10000;
            const long long left = step - plays % step;
            if (week)
            {
                const long long eta = (left * 7 + week - 1) / week;
                rows.push_back({"Next milestone (" + std::to_string(plays + left) + ")",
                                std::to_string(eta) + (eta == 1 ? " day" : " days")});
            }
            rows.push_back({});
            for (const JsonValue* track : list(root, "recenttracks.track"))
                rows.push_back({text(*track, "artist.#text") + " - " + text(*track, "name"),
                                text(*track, "@attr.nowplaying") == "true"
                                    ? "now playing"
                                    : date(std::atoll(text(*track, "date.uts").c_str()), "%Y-%m-%d %H:%M"),
                                text(*track, "url")});
        }
    }
    else if (!code)
    {
        code = call(user,
                    std::string("&limit=10&method=") + TOP_METHODS[tab - 1][0] +
                        "&period=" + LASTFM_STATS_PERIODS[period][0],
                    root, message);
        for (const JsonValue* item : list(root, TOP_METHODS[tab - 1][1]))
        {
            const std::string artist = text(*item, "artist.name");
            rows.push_back({(artist.empty() ? "" : artist + " - ") + text(*item, "name"), text(*item, "playcount"),
                            text(*item, "url"), std::to_string(rows.size() + 1)});
        }
    }

    proRequired = code == 33;
    if (code == 29 && now >= retryAfter)
        retryAfter = now + ScrobbleQueue::drainCooldown().count();
    if (code)
        rows = {{code == 33   ? "Statistics need Pro on the Last.fm account that owns the API key. "
                                "Scrobbling is not affected."
                 : code == 29 ? "Last.fm rate limit reached. Try again later."
                              : message}};
    else if (rows.empty())
        rows = {{"No scrobbles in this period."}};
    return rows;
}
} // namespace

std::vector<LastfmStatsRow> lastfmStatsRows(int tab, int period, std::function<void()> onChange)
{
    if (tab < 0 || tab >= (int)std::size(LASTFM_STATS_TABS) ||
        (tab && (period < 0 || period >= (int)std::size(LASTFM_STATS_PERIODS))))
        return {};

    const LastfmAuthState auth = lastfmGetAuthState();
    if (!auth.isAuthenticated)
        return {{"Not logged in to Last.fm."}};

    std::lock_guard<std::mutex> lock(statsMutex);
    if (auth.username != cacheUser)
    {
        cache.clear();
        cacheUser = auth.username;
    }
    const auto it = cache.find(key(tab, period));
    std::vector<LastfmStatsRow> out = it == cache.end() ? std::vector<LastfmStatsRow>{{"Loading..."}} : it->second;
    if (it == cache.end() && !busy && !taskAbort().is_aborting())
    {
        busy = true;
        if (task.joinable())
            task.join();
        task = std::thread(
            [tab, period, onChange, user = auth.username]
            {
                std::vector<LastfmStatsRow> result = fetch(tab, period, user);
                if (taskAbort().is_aborting())
                    return;
                std::lock_guard<std::mutex> lock(statsMutex);
                if (user == cacheUser)
                    cache[key(tab, period)] = std::move(result);
                busy = false;
                fb2k::inMainThread(onChange);
            });
    }
    if (!tab)
    {
        const auto pending = LastfmCore::instance().scrobbler().pendingScrobbles();
        const int more = std::max<int>((int)pending.size() - 10, 0);
        out.push_back({});
        out.push_back({"Pending scrobbles", std::to_string(pending.size())});
        for (auto it = pending.rbegin(); it != pending.rend() - more; ++it)
            out.push_back({it->artist + " - " + it->title, date(it->startTimestamp, "%Y-%m-%d %H:%M"),
                           "https://www.last.fm/music/" + urlPart(it->artist) + "/_/" + urlPart(it->title)});
        if (more)
            out.push_back({"and " + std::to_string(more) + " more"});
    }
    return out;
}

void lastfmStatsClear()
{
    std::lock_guard<std::mutex> lock(statsMutex);
    cache.clear();
}

class LastfmStatsShutdownHook : public initquit
{
  public:
    void on_quit() override
    {
        taskAbort().set();
        if (task.joinable())
            task.join();
    }
};

static initquit_factory_t<LastfmStatsShutdownHook> lastfmStatsShutdownHookFactory;
