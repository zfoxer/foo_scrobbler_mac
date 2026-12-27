//
//  scrobbling.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <cstdint>
#include <ctime>

#include "track_info.h"

bool scrobblingAnyAuthenticated();
bool scrobblingAnyAccount();
bool scrobblingIsPaused();
void scrobblingOnNowPlaying(const TrackInfo& track);
void scrobblingSendNowPlayingOnly(const TrackInfo& track, bool resend);
void scrobblingRemoveNowPlaying();
std::uint64_t scrobblingQueue(const TrackInfo& track, double playbackSeconds, std::time_t startWallclock,
                              bool lastfmDue, bool listenbrainzDue, std::uint64_t id);
void scrobblingRefreshPending(std::uint64_t id, const TrackInfo& track);
void scrobblingRetry();
