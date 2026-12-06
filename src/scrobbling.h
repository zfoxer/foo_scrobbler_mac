//
//  scrobbling.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <cstdint>
#include <ctime>

#include "lastfm_track_info.h"

bool scrobblingAnyAuthenticated();
bool scrobblingOnNowPlaying(const LastfmTrackInfo& track);
bool scrobblingSendNowPlayingOnly(const LastfmTrackInfo& track);
void scrobblingRemoveNowPlaying();
std::uint64_t scrobblingQueue(const LastfmTrackInfo& track, double playbackSeconds, std::time_t startWallclock);
void scrobblingRefreshPending(std::uint64_t id, const LastfmTrackInfo& track);
void scrobblingRetry();
