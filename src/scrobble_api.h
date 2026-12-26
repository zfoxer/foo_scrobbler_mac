//
//  scrobble_api.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <ctime>
#include <string>
#include <vector>

#include "scrobble_result.h"
#include "track_info.h"

struct ScrobbleRequest
{
    TrackInfo track;
    double playbackSeconds = 0.0;
    std::time_t startTimestamp = 0;
};

struct TrackOutcome
{
    bool accepted = true;
    int ignoredCode = 0;
    std::string ignoredText;
};

class IScrobbleApi
{
  public:
    virtual ~IScrobbleApi() = default;

    virtual const char* name() const = 0;
    virtual bool isAuthenticated() const = 0;
    virtual bool hasAccount() const = 0;
    virtual bool isSuspended() const = 0;
    virtual ScrobbleResult updateNowPlaying(const TrackInfo& track, abort_callback& abort) = 0;
    virtual ScrobbleResult removeNowPlaying(abort_callback& abort) = 0;
    virtual ScrobbleResult scrobble(const TrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                                    abort_callback& abort, TrackOutcome* outOutcome) = 0;
    virtual ScrobbleResult scrobbleBatch(const std::vector<ScrobbleRequest>& requests, abort_callback& abort,
                                         std::vector<TrackOutcome>* outPerTrack) = 0;
    virtual void logout() = 0;
    virtual std::string sessionError() const
    {
        return {};
    }
};
