//
//  listenbrainz_client.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <mutex>
#include <string>

#include "scrobble_api.h"
#include "util.h"

enum class ListenBrainzTokenCheck
{
    Valid,
    Invalid,
    Failed
};

ListenBrainzTokenCheck listenbrainzValidateToken(const std::string& token, std::string& outUser, abort_callback& abort);
bool listenbrainzGet(const std::string& path, foo_scrobbler::util::json::Value& outReply, abort_callback& abort);

class ListenBrainzClient final : public IScrobbleApi
{
  public:
    const char* name() const override
    {
        return "ListenBrainz";
    }

    bool isAuthenticated() const override;
    bool hasAccount() const override;
    bool isSuspended() const override;
    ScrobbleResult updateNowPlaying(const TrackInfo& track, abort_callback& abort) override;
    ScrobbleResult removeNowPlaying(abort_callback& abort) override;
    ScrobbleResult scrobble(const TrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                            abort_callback& abort, TrackOutcome* outOutcome) override;
    ScrobbleResult scrobbleBatch(const std::vector<ScrobbleRequest>& requests, abort_callback& abort,
                                 std::vector<TrackOutcome>* outPerTrack) override;
    void logout() override;
    std::string sessionError() const override;

  private:
    ScrobbleResult submit(const char* path, const std::string& json, abort_callback& abort, int quietCode = 0,
                          bool batch = false);

    mutable std::mutex errorMutex;
    std::string authError;
};
