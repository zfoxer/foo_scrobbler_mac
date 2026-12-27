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
#include "settings.h"

static ScrobblePipeline& lastfmScrobbler()
{
    return LastfmCore::instance().scrobbler();
}

bool scrobblingAnyAuthenticated()
{
    return lastfmIsAuthenticated() || listenbrainzIsAuthenticated();
}

bool scrobblingAnyAccount()
{
    ScrobblePipeline* listenbrainz = listenbrainzScrobbler();
    return lastfmScrobbler().hasAccount() || (listenbrainz && listenbrainz->hasAccount());
}

bool scrobblingIsPaused()
{
    ScrobblePipeline* listenbrainz = listenbrainzScrobbler();
    return scrobblingAnyAccount() && (!lastfmScrobbler().hasAccount() || scrobblingIsPaused(ScrobbleService::Lastfm)) &&
           (!listenbrainz || !listenbrainz->hasAccount() || scrobblingIsPaused(ScrobbleService::ListenBrainz));
}

void scrobblingOnNowPlaying(const TrackInfo& track)
{
    lastfmScrobbler().onNowPlaying(track);
    if (ScrobblePipeline* listenbrainz = listenbrainzScrobbler())
        listenbrainz->onNowPlaying(track);
}

void scrobblingSendNowPlayingOnly(const TrackInfo& track, bool resend)
{
    lastfmScrobbler().sendNowPlayingOnly(track, resend);
    if (ScrobblePipeline* listenbrainz = listenbrainzScrobbler())
        listenbrainz->sendNowPlayingOnly(track, resend);
}

void scrobblingRemoveNowPlaying()
{
    lastfmScrobbler().removeNowPlayingStatus();
    if (ScrobblePipeline* listenbrainz = listenbrainzScrobbler())
        listenbrainz->removeNowPlayingStatus();
}

std::uint64_t scrobblingQueue(const TrackInfo& track, double playbackSeconds, std::time_t startWallclock,
                              bool lastfmDue, bool listenbrainzDue, std::uint64_t id)
{
    const std::uint64_t lastfmId =
        lastfmDue ? lastfmScrobbler().queueScrobble(track, playbackSeconds, startWallclock, true, id) : 0;
    id = id ? id : lastfmId;
    ScrobblePipeline* listenbrainz = listenbrainzDue ? listenbrainzScrobbler() : nullptr;
    const std::uint64_t listenbrainzId =
        listenbrainz ? listenbrainz->queueScrobble(track, playbackSeconds, startWallclock, true, id) : 0;
    return id ? id : listenbrainzId;
}

void scrobblingRefreshPending(std::uint64_t id, const TrackInfo& track)
{
    lastfmScrobbler().refreshPendingMetadata(id, track);
    if (ScrobblePipeline* listenbrainz = listenbrainzScrobbler())
        listenbrainz->refreshPendingMetadata(id, track);
}

void scrobblingRetry()
{
    lastfmScrobbler().retryAsync();
    if (ScrobblePipeline* listenbrainz = listenbrainzScrobbler())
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
