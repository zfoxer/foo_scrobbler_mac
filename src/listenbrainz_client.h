//
//  listenbrainz_client.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <mutex>
#include <string>

#include "lastfm_scrobble_api.h"

enum class ListenBrainzTokenCheck
{
    Valid,
    Invalid,
    Failed
};

ListenBrainzTokenCheck listenbrainzValidateToken(const std::string& token, std::string& outUser, abort_callback& abort);

class ListenBrainzClient final : public IScrobbleApi
{
  public:
    const char* name() const override
    {
        return "ListenBrainz";
    }

    bool isAuthenticated() const override;
    bool isSuspended() const override;
    LastfmScrobbleResult updateNowPlaying(const LastfmTrackInfo& track, abort_callback& abort) override;
    LastfmScrobbleResult removeNowPlaying(abort_callback& abort) override;
    LastfmScrobbleResult scrobble(const LastfmTrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                                  abort_callback& abort, LastfmTrackOutcome* outOutcome) override;
    LastfmScrobbleResult scrobbleBatch(const std::vector<LastfmScrobbleRequest>& requests, abort_callback& abort,
                                       std::vector<LastfmTrackOutcome>* outPerTrack) override;
    void logout() override;
    std::string sessionError() const override;

  private:
    LastfmScrobbleResult submit(const char* path, const std::string& json, abort_callback& abort, int quietCode = 0);

    mutable std::mutex errorMutex;
    std::string authError;
};
