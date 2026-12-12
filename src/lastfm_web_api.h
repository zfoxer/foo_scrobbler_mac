//
//  lastfm_web_api.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <ctime>
#include <string>
#include <vector>

#include "scrobble_api.h"

class LastfmWebApi
{
  public:
    ScrobbleResult updateNowPlaying(const TrackInfo& track, abort_callback& abort);
    ScrobbleResult removeNowPlaying(abort_callback& abort);
    ScrobbleResult scrobble(const TrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                            abort_callback& abort, TrackOutcome* outOutcome = nullptr);
    ScrobbleResult scrobbleBatch(const std::vector<ScrobbleRequest>& requests, abort_callback& abort,
                                 std::vector<TrackOutcome>* outPerTrack = nullptr);
    bool get(const std::string& query, pfc::string8& outBody, abort_callback& abort);
};

bool lastfmApiKeyRejected();
