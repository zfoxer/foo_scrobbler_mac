//
//  listenbrainz_stats.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "listenbrainz_stats.h"
#include "listenbrainz.h"
#include "listenbrainz_client.h"

#include <algorithm>
#include <stdexcept>

namespace
{
struct Entity
{
    const char* path;
    const char* items;
    const char* title;
    const char* mbid;
    const char* page;
};

static const Entity ENTITIES[] = {
    {"artists", "payload.artists", "artist_name", "artist_mbid", "artist"},
    {"release-groups", "payload.release_groups", "release_group_name", "release_group_mbid", "album"},
    {"recordings", "payload.recordings", "track_name", "recording_mbid", "track"}};

static constexpr std::size_t PAGE_SIZE = 1000;

static std::string link(const std::string& page, const std::string& mbid, const std::string& name)
{
    return "https://listenbrainz.org/" +
           (mbid.empty() ? "search/?search_type=" + page + "&search_term=" + foo_scrobbler::util::urlEncode(name)
                         : page + "/" + foo_scrobbler::util::urlEncode(mbid) + "/");
}

class ListenBrainzStats : public ScrobbleStats
{
  public:
    ListenBrainzStats()
        : ScrobbleStats("ListenBrainz",
                        {{"week", "Last week"},
                         {"month", "Last month"},
                         {"quarter", "Last quarter"},
                         {"half_yearly", "Last half-year"},
                         {"year", "Last year"},
                         {"this_week", "This week"},
                         {"this_month", "This month"},
                         {"this_year", "This year"},
                         {"all_time", "All time"}},
                        "Powered by ListenBrainz", "https://listenbrainz.org")
    {
    }

    std::string user() const override
    {
        return listenbrainzIsAuthenticated() ? listenbrainzUsername() : "";
    }

  protected:
    ScrobblePipeline* pipeline() const override
    {
        return listenbrainzScrobbler();
    }

    std::string trackUrl(const std::string& artist, const std::string& title, const std::string& mbid) const override
    {
        return link("track", mbid, artist + " " + title);
    }

    Overview fetchOverview(const std::string& user, std::time_t now) override
    {
        const std::string name = foo_scrobbler::util::urlEncode(user);
        const std::string stats = "stats/user/" + name;
        const auto total = [](const JsonValue& reply, const char* path)
        { return reply.at("payload") ? number(reply, path) : -1; };

        Overview out;
        out.plays = number(call("user/" + name + "/listen-count"), "payload.count");
        out.loved = number(call("feedback/user/" + name + "/get-feedback?score=1&count=0"), "total_count");
        const std::string dayEnd = "&max_ts=" + std::to_string(midnight(now, -1, 1));
        out.dayLastYear = (long long)listens(name, midnight(now, -1, 0) - 1, dayEnd, out.since).size();

        JsonValue root = call("user/" + name + "/playing-now");
        for (const JsonValue* listen : list(root, "payload.listens"))
            out.recent.push_back(entry(*listen));
        const std::vector<Entry> week = listens(name, now - 7 * 86400, "", out.since);
        const long long today = midnight(now, 0, 0);
        out.week = (long long)week.size();
        out.today =
            std::count_if(week.begin(), week.end(), [today](const Entry& listen) { return listen.time >= today; });
        out.recent.insert(out.recent.end(), week.rbegin(), week.rbegin() + std::min<std::size_t>(week.size(), 10));

        root = call(stats + "/artists?range=all_time&count=" + std::to_string(PAGE_SIZE));
        out.calculated = number(root, "payload.last_updated");
        out.artists = total(root, "payload.total_artist_count");
        out.eddington = root.at("payload") ? 0 : -1;
        for (const JsonValue* artist : list(root, "payload.artists"))
            if (number(*artist, "listen_count") > out.eddington)
                ++out.eddington;
        out.albums = out.tracks = -1;
        if (out.artists < 0)
            return out;

        out.albums = total(call(stats + "/release-groups?range=all_time&count=0"), "payload.total_release_group_count");
        out.tracks = total(call(stats + "/recordings?range=all_time&count=0"), "payload.total_recording_count");
        return out;
    }

    Top fetchTop(const std::string& user, int tab, const char* period) override
    {
        const Entity& entity = ENTITIES[tab - 1];
        const JsonValue root = call("stats/user/" + foo_scrobbler::util::urlEncode(user) + "/" + entity.path +
                                    "?count=10&range=" + period);
        if (!root.at("payload"))
            throw std::runtime_error("ListenBrainz has no statistics for this period.");

        Top out;
        out.calculated = number(root, "payload.last_updated");
        for (const JsonValue* item : list(root, entity.items))
        {
            const std::string artist = tab > 1 ? text(*item, "artist_name") : "";
            const std::string title = text(*item, entity.title);
            out.entries.push_back({artist, title, link(entity.page, text(*item, entity.mbid), artist + " " + title),
                                   number(*item, "listen_count")});
        }
        return out;
    }

  private:
    static JsonValue call(const std::string& path)
    {
        JsonValue root;
        if (!listenbrainzGet(path, root, aborter()) || (!root.isObject() && path.rfind("stats/", 0) != 0))
            throw std::runtime_error("Could not reach ListenBrainz.");

        const long long code = number(root, "code");
        if (code == 429)
            throw RateLimited();
        if (code)
            throw std::runtime_error("ListenBrainz error " + std::to_string(code) + ": " + text(root, "error"));
        return root;
    }

    Entry entry(const JsonValue& listen) const
    {
        const std::string artist = text(listen, "track_metadata.artist_name");
        const std::string title = text(listen, "track_metadata.track_name");
        const std::string mbid = text(listen, "track_metadata.mbid_mapping.recording_mbid");
        return {artist, title, trackUrl(artist, title, mbid), 0, number(listen, "listened_at")};
    }

    std::vector<Entry> listens(const std::string& name, long long from, const std::string& until,
                               long long& oldest) const
    {
        std::vector<Entry> out;
        for (bool more = true; more;)
        {
            const JsonValue root = call("user/" + name + "/listens?count=" + std::to_string(PAGE_SIZE) +
                                        "&min_ts=" + std::to_string(from) + until);
            const auto page = list(root, "payload.listens");
            for (auto it = page.rbegin(); it != page.rend(); ++it)
                out.push_back(entry(**it));
            oldest = number(root, "payload.oldest_listen_ts");

            more = page.size() == PAGE_SIZE && out.back().time > from;
            if (more)
                from = out.back().time;
        }
        return out;
    }
};

static initquit_factory_t<ListenBrainzStats> listenbrainzStatsFactory;
} // namespace

ScrobbleStats& listenbrainzStats()
{
    return listenbrainzStatsFactory.get_static_instance();
}
