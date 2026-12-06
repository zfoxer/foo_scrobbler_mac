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

#include "lastfm_scrobble_api.h"

class LastfmWebApi
{
  public:
    LastfmScrobbleResult updateNowPlaying(const LastfmTrackInfo& track, abort_callback& abort);
    LastfmScrobbleResult removeNowPlaying(abort_callback& abort);
    LastfmScrobbleResult scrobble(const LastfmTrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                                  abort_callback& abort, LastfmTrackOutcome* outOutcome = nullptr);
    LastfmScrobbleResult scrobbleBatch(const std::vector<LastfmScrobbleRequest>& requests, abort_callback& abort,
                                       std::vector<LastfmTrackOutcome>* outPerTrack = nullptr);
    bool get(const std::string& query, pfc::string8& outBody, abort_callback& abort);
};

bool lastfmApiKeyRejected();
