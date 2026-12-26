//
//  lastfm_client.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <string>
#include <ctime>
#include <vector>

#include "lastfm_auth_api.h"
#include "track_info.h"
#include "scrobble_result.h"
#include "lastfm_web_api.h"

class LastfmClient final : public ILastfmAuthApi, public IScrobbleApi
{
  public:
    LastfmClient() = default;

    const char* name() const override
    {
        return "Last.fm";
    }

    // Auth state (from cfg)
    bool isAuthenticated() const override;
    bool hasAccount() const override;
    bool isSuspended() const override;

    // Web API (thin wrappers)
    ScrobbleResult updateNowPlaying(const TrackInfo& track, abort_callback& abort) override;
    ScrobbleResult removeNowPlaying(abort_callback& abort) override;
    ScrobbleResult scrobble(const TrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                            abort_callback& abort, TrackOutcome* outOutcome = nullptr) override;
    ScrobbleResult scrobbleBatch(const std::vector<ScrobbleRequest>& requests, abort_callback& abort,
                                 std::vector<TrackOutcome>* outPerTrack = nullptr) override;
    bool get(const std::string& query, pfc::string8& outBody, abort_callback& abort);

    // ILastfmAuthApi
    bool startAuth(std::string& outUrl) override;
    LastfmSessionResult completeAuth(LastfmAuthState& outState) override;
    void logout() override;
    bool hasPendingToken() const override;

  private:
    LastfmWebApi api;
};
