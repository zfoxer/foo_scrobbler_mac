//
//  scrobble_queue.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "scrobble_api.h"

class ScrobbleQueue
{
  public:
    static constexpr const char* QUEUE_VERSION = "#FSQ2";

    struct Store
    {
        cfg_string& pending;
        cfg_int& dailyBudget;
        cfg_int& scrobblesToday;
        cfg_int& dayStamp;
    };

    ScrobbleQueue(IScrobbleApi& client, Store store, std::function<void()> onInvalidSession);

    void setShuttingDownFlag(std::atomic<bool>* flag)
    {
        shuttingDown_ = flag;
    }

    // Called when metadata changes before submit
    void refreshPendingScrobbleMetadata(std::uint64_t id, const TrackInfo& track);

    // Queue a scrobble for retry
    std::uint64_t queueScrobbleForRetry(const TrackInfo& track, double playbackSeconds, bool refreshOnSubmit,
                                        std::time_t startTimestamp, std::uint64_t id = 0);

    // Retry logic
    void retryQueuedScrobbles(abort_callback& abort);

    // Introspection
    std::size_t getPendingScrobbleCount() const;
    bool hasDueScrobble(std::time_t now);

    // Clear all pending scrobbles (persistent storage)
    void clearAll();

    static bool drainEnabled();
    static std::chrono::seconds drainCooldown();

    struct QueuedScrobble
    {
        std::uint64_t id = 0;
        std::string artist;
        std::string title;
        std::string album;
        std::string albumArtist;
        std::string mbid;
        std::string extraMbids;
        double durationSeconds = 0.0;
        double playbackSeconds = 0.0;
        std::time_t startTimestamp = 0;
        bool refreshOnSubmit = false;
        int retryCount = 0;
        int otherErrorCount = 0;
        std::time_t nextRetryTimestamp = 0;
    };
    std::vector<QueuedScrobble> getPendingScrobbles() const;

  private:
    struct RetryUpdate
    {
        std::uint64_t id = 0;
        bool remove = false;
        int newRetryCount = 0;
        int newOtherErrorCount = 0;
        std::time_t newNextRetryTimestamp = 0;
    };

    struct DispatchOutcome
    {
        std::vector<RetryUpdate> updates;
        bool rateLimited = false;
        std::time_t cooldownSeconds = 0;
    };

    void ensureCacheLoadedLocked() const;
    void saveCacheLocked();

    static std::string escapeField(const std::string& in);
    static std::string unescapeField(const std::string& in);
    static std::string serializeScrobble(const QueuedScrobble& q);
    static RetryUpdate makeFailureRetryUpdate(const QueuedScrobble& q, ScrobbleResult result, std::time_t nowSchedule,
                                              const IScrobbleApi& client);

    static DispatchOutcome
    dispatchAndBuildRetryUpdates(const std::vector<QueuedScrobble>& snapshot, unsigned maxToAttempt,
                                 const std::function<bool()>& isShuttingDown, IScrobbleApi& client,
                                 const std::function<void()>& onInvalidSession, cfg_int& scrobblesToday,
                                 int64_t dailyBudget, abort_callback& abort);
    static DispatchOutcome
    dispatchSinglesAndBuildRetryUpdates(const std::vector<QueuedScrobble>& snapshot, unsigned maxToAttempt,
                                        const std::function<bool()>& isShuttingDown, IScrobbleApi& client,
                                        const std::function<void()>& onInvalidSession, cfg_int& scrobblesToday,
                                        int64_t dailyBudget, abort_callback& abort);
    static void mergeRetryUpdates(std::vector<QueuedScrobble>& latest, const std::vector<RetryUpdate>& updates);

    void enterRateLimitCooldownLocked(std::time_t now, std::time_t cooldownSeconds);
    bool isRateLimitedLocked(std::time_t now);
    std::atomic<bool>* shuttingDown_ = nullptr;
    IScrobbleApi& client;
    std::function<void()> onInvalidSession;
    Store store_;

    mutable std::mutex mutex;
    mutable std::vector<QueuedScrobble> cache_;
    mutable bool cacheLoaded_ = false;
    std::time_t rateLimitedUntil_ = 0;
    bool rateLimitLogged_ = false;
};
