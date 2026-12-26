//
//  lastfm_client.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_client.h"
#include "lastfm_auth.h"
#include "lastfm_state.h"
#include "settings.h"

bool LastfmClient::isSuspended() const
{
    return scrobblingIsPaused(ScrobbleService::Lastfm);
}

bool LastfmClient::isAuthenticated() const
{
    return lastfmIsAuthenticated();
}

bool LastfmClient::hasAccount() const
{
    return lastfmIsAuthenticated() || !lastfmGetAuthState().username.empty();
}

ScrobbleResult LastfmClient::updateNowPlaying(const TrackInfo& track, abort_callback& abort)
{
    return api.updateNowPlaying(track, abort);
}

ScrobbleResult LastfmClient::removeNowPlaying(abort_callback& abort)
{
    return api.removeNowPlaying(abort);
}

ScrobbleResult LastfmClient::scrobble(const TrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                                      abort_callback& abort, TrackOutcome* outOutcome)
{
    return api.scrobble(track, playbackSeconds, startTimestamp, abort, outOutcome);
}

ScrobbleResult LastfmClient::scrobbleBatch(const std::vector<ScrobbleRequest>& requests, abort_callback& abort,
                                           std::vector<TrackOutcome>* outPerTrack)
{
    return api.scrobbleBatch(requests, abort, outPerTrack);
}

bool LastfmClient::get(const std::string& query, pfc::string8& outBody, abort_callback& abort)
{
    return api.get(query, outBody, abort);
}

bool LastfmClient::startAuth(std::string& outUrl)
{
    return lastfmBeginAuth(outUrl);
}

LastfmSessionResult LastfmClient::completeAuth(LastfmAuthState& outState)
{
    return lastfmCompleteAuthFromCallbackUrl("", outState);
}

void LastfmClient::logout()
{
    lastfmClearAuthentication();
}

bool LastfmClient::hasPendingToken() const
{
    return lastfmHasPendingToken();
}
