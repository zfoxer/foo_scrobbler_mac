//
//  lastfm_stats.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_stats.h"
#include "lastfm_core.h"
#include "lastfm_state.h"

#include <stdexcept>

namespace
{
static const char* const TOP_METHODS[][2] = {{"user.getTopArtists", "topartists.artist"},
                                             {"user.getTopAlbums", "topalbums.album"},
                                             {"user.getTopTracks", "toptracks.track"}};

static std::string urlPart(const std::string& value)
{
    std::string out;
    for (const char c : value)
        out += c == ' ' ? "+" : c == '+' ? "%252B" : foo_scrobbler::util::urlEncode({c});
    return out;
}

class LastfmStats : public ScrobbleStats
{
  public:
    LastfmStats()
        : ScrobbleStats("Last.fm",
                        {{"7day", "Last 7 days"},
                         {"1month", "Last 30 days"},
                         {"3month", "Last 3 months"},
                         {"6month", "Last 6 months"},
                         {"12month", "Last 12 months"},
                         {"overall", "All time"}},
                        "Powered by AudioScrobbler and Last.fm", "https://www.last.fm")
    {
    }

    std::string user() const override
    {
        const LastfmAuthState auth = lastfmGetAuthState();
        return auth.isAuthenticated ? auth.username : "";
    }

  protected:
    ScrobblePipeline* pipeline() const override
    {
        return &LastfmCore::instance().scrobbler();
    }

    std::string trackUrl(const std::string& artist, const std::string& title, const std::string&) const override
    {
        return "https://www.last.fm/music/" + urlPart(artist) + "/_/" + urlPart(title);
    }

    Overview fetchOverview(const std::string& user, std::time_t now) override
    {
        Overview out;
        JsonValue root = call(user, "&method=user.getInfo");
        out.since = number(root, "user.registered.unixtime");
        out.plays = number(root, "user.playcount");
        out.artists = number(root, "user.artist_count");
        out.albums = number(root, "user.album_count");
        out.tracks = number(root, "user.track_count");

        for (long long page = 1, pages = 1; page <= pages; ++page)
        {
            root = call(user, "&method=user.getTopArtists&limit=200&page=" + std::to_string(page));
            pages = number(root, "topartists.@attr.totalPages");
            for (const JsonValue* artist : list(root, "topartists.artist"))
                if (number(*artist, "playcount") > out.eddington)
                    ++out.eddington;
                else
                    pages = 0;
        }

        const auto recent = [&](int limit, const std::string& range)
        { return call(user, "&method=user.getRecentTracks&limit=" + std::to_string(limit) + "&from=" + range); };
        out.loved = number(call(user, "&method=user.getLovedTracks&limit=1"), "lovedtracks.@attr.total");
        out.today = number(recent(1, std::to_string(midnight(now, 0, 0))), "recenttracks.@attr.total");
        out.dayLastYear =
            number(recent(1, std::to_string(midnight(now, -1, 0)) + "&to=" + std::to_string(midnight(now, -1, 1))),
                   "recenttracks.@attr.total");
        root = recent(10, std::to_string(now - 7 * 86400));
        out.week = number(root, "recenttracks.@attr.total");
        for (const JsonValue* track : list(root, "recenttracks.track"))
            out.recent.push_back({text(*track, "artist.#text"), text(*track, "name"), text(*track, "url"), 0,
                                  number(*track, "date.uts")});
        return out;
    }

    Top fetchTop(const std::string& user, int tab, const char* period) override
    {
        Top out;
        const JsonValue root =
            call(user, std::string("&limit=10&method=") + TOP_METHODS[tab - 1][0] + "&period=" + period);
        for (const JsonValue* item : list(root, TOP_METHODS[tab - 1][1]))
            out.entries.push_back(
                {text(*item, "artist.name"), text(*item, "name"), text(*item, "url"), number(*item, "playcount")});
        return out;
    }

  private:
    JsonValue call(const std::string& user, const std::string& query)
    {
        pfc::string8 body;
        JsonValue root;
        long long code = 33;
        if (!proRequired)
        {
            if (!LastfmCore::instance().client().get("&user=" + foo_scrobbler::util::urlEncode(user) + query, body,
                                                     aborter()) ||
                !foo_scrobbler::util::json::parse(body.c_str(), root))
                throw std::runtime_error("Could not reach Last.fm.");
            code = number(root, "error");
        }

        proRequired = code == 33;
        if (proRequired)
            throw std::runtime_error("Statistics need Pro on the Last.fm account that owns the API key. "
                                     "Scrobbling is not affected.");
        if (code == 29)
            throw RateLimited();
        if (code)
            throw std::runtime_error("Last.fm error " + std::to_string(code) + ": " + text(root, "message"));
        return root;
    }

    bool proRequired = false;
};

static initquit_factory_t<LastfmStats> lastfmStatsFactory;
} // namespace

ScrobbleStats& lastfmStats()
{
    return lastfmStatsFactory.get_static_instance();
}
