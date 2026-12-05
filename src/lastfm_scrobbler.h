//
//  lastfm_scrobbler.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos.
//

#pragma once

#include <ctime>
#include <cstdint>
#include <atomic>
#include <mutex>

#include "lastfm_queue.h"
#include "lastfm_track_info.h"
#include "lastfm_worker.h"

class LastfmClient;
class LastfmWorker;
struct LastfmAuthState;

class LastfmScrobbler
{
  public:
    explicit LastfmScrobbler(LastfmClient& client);
    ~LastfmScrobbler();

    void shutdown();
    bool onNowPlaying(const LastfmTrackInfo& track);
    bool sendNowPlayingOnly(const LastfmTrackInfo& track);
    void removeNowPlayingStatus();
    void refreshPendingMetadata(std::uint64_t id, const LastfmTrackInfo& track);

    std::uint64_t queueScrobble(const LastfmTrackInfo& track, double playbackSeconds, std::time_t startWallclock,
                                bool refreshOnSubmit);

    void retryAsync();
    void clearQueue();
    void resetInvalidSessionHandling();
    void onAuthenticationRecovered();
    void onAuthenticated(const LastfmAuthState& state);
    std::size_t pendingCount() const
    {
        return queue.getPendingScrobbleCount();
    }

  private:
    void handleInvalidSessionOnce();
    void dispatchRetryIfDue(const char* reasonTag);

  private:
    LastfmClient& client;
    LastfmQueue queue;
    LastfmWorker worker; //  Kepp the order for proper destruction later.
    std::atomic<bool> invalidSessionHandled{false};
    std::atomic<bool> shuttingDown{false};
};
