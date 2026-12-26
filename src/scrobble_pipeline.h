//
//  scrobble_pipeline.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos.
//

#pragma once

#include <ctime>
#include <cstdint>
#include <atomic>
#include <mutex>

#include "scrobble_queue.h"
#include "track_info.h"
#include "scrobble_worker.h"

class ScrobbleWorker;

class ScrobblePipeline
{
  public:
    explicit ScrobblePipeline(IScrobbleApi& client, ScrobbleQueue::Store store);
    ~ScrobblePipeline();

    void shutdown();
    void onNowPlaying(const TrackInfo& track);
    void sendNowPlayingOnly(const TrackInfo& track, bool resend);
    void removeNowPlayingStatus();
    void refreshPendingMetadata(std::uint64_t id, const TrackInfo& track);

    std::uint64_t queueScrobble(const TrackInfo& track, double playbackSeconds, std::time_t startWallclock,
                                bool refreshOnSubmit, std::uint64_t id = 0);

    void retryAsync();
    void clearQueue();
    void resetInvalidSessionHandling();
    void onAuthenticationRecovered();
    bool hasAccount() const
    {
        return client.isAuthenticated() || invalidSessionHandled.load();
    }
    std::size_t pendingCount() const
    {
        return queue.getPendingScrobbleCount();
    }
    std::vector<ScrobbleQueue::QueuedScrobble> pendingScrobbles() const
    {
        return queue.getPendingScrobbles();
    }

  private:
    void startWorker();
    void handleInvalidSessionOnce();
    void dispatchRetryIfDue(const char* reasonTag);

  private:
    IScrobbleApi& client;
    ScrobbleQueue queue;
    ScrobbleWorker worker; //  Kepp the order for proper destruction later.
    std::atomic<bool> invalidSessionHandled{false};
    std::atomic<bool> shuttingDown{false};
    bool nowPlayingShown = false;
};
