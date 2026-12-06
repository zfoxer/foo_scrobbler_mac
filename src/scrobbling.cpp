//
//  scrobbling.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "scrobbling.h"
#include "lastfm_core.h"
#include "lastfm_state.h"
#include "listenbrainz.h"

static LastfmScrobbler& lastfmScrobbler()
{
    return LastfmCore::instance().scrobbler();
}

bool scrobblingAnyAuthenticated()
{
    return lastfmIsAuthenticated() || listenbrainzIsAuthenticated();
}

bool scrobblingOnNowPlaying(const LastfmTrackInfo& track)
{
    const bool sent = lastfmScrobbler().onNowPlaying(track);
    LastfmScrobbler* listenbrainz = listenbrainzScrobbler();
    return (listenbrainz && listenbrainz->onNowPlaying(track)) || sent;
}

bool scrobblingSendNowPlayingOnly(const LastfmTrackInfo& track)
{
    const bool sent = lastfmScrobbler().sendNowPlayingOnly(track);
    LastfmScrobbler* listenbrainz = listenbrainzScrobbler();
    return (listenbrainz && listenbrainz->sendNowPlayingOnly(track)) || sent;
}

void scrobblingRemoveNowPlaying()
{
    lastfmScrobbler().removeNowPlayingStatus();
    if (LastfmScrobbler* listenbrainz = listenbrainzScrobbler())
        listenbrainz->removeNowPlayingStatus();
}

std::uint64_t scrobblingQueue(const LastfmTrackInfo& track, double playbackSeconds, std::time_t startWallclock)
{
    const std::uint64_t id = lastfmScrobbler().queueScrobble(track, playbackSeconds, startWallclock, true);
    LastfmScrobbler* listenbrainz = listenbrainzScrobbler();
    const std::uint64_t listenbrainzId =
        listenbrainz ? listenbrainz->queueScrobble(track, playbackSeconds, startWallclock, true, id) : 0;
    return id ? id : listenbrainzId;
}

void scrobblingRefreshPending(std::uint64_t id, const LastfmTrackInfo& track)
{
    lastfmScrobbler().refreshPendingMetadata(id, track);
    if (LastfmScrobbler* listenbrainz = listenbrainzScrobbler())
        listenbrainz->refreshPendingMetadata(id, track);
}

void scrobblingRetry()
{
    lastfmScrobbler().retryAsync();
    if (LastfmScrobbler* listenbrainz = listenbrainzScrobbler())
        listenbrainz->retryAsync();
}

class ScrobblingInitQuit : public initquit
{
  public:
    void on_init() override
    {
        fb2k::inMainThread(
            []
            {
                lastfmScrobbler();
                listenbrainzScrobbler();
            });
    }
};

static initquit_factory_t<ScrobblingInitQuit> scrobblingInitQuitFactory;
