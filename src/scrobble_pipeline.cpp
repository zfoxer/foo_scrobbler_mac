//
//  scrobble_pipeline.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "scrobble_pipeline.h"
#include "settings.h"
#include "debug.h"

#include <foobar2000/SDK/main_thread_callback.h>
#include <foobar2000/SDK/popup_message.h>

#include <ctime>
#include <thread>
#include <chrono>

ScrobblePipeline::ScrobblePipeline(IScrobbleApi& client, ScrobbleQueue::Store store)
    : client(client), queue(client, store, [this]() { handleInvalidSessionOnce(); }),
      worker(
          client, queue,
          []
          {
              ScrobbleWorker::Config c;
              c.drainEnabled = &ScrobbleQueue::drainEnabled;
              c.drainMinInterval = ScrobbleQueue::drainCooldown();
              return c;
          }(),
          [this]() { handleInvalidSessionOnce(); })
{
    queue.setShuttingDownFlag(&shuttingDown);
    if (client.isAuthenticated())
        startWorker();
}

void ScrobblePipeline::startWorker()
{
    if (shuttingDown.load(std::memory_order_acquire) || !worker.start())
        return;

    FS_DEBUG(client.name() << " startup: authenticated=" << (client.isAuthenticated() ? "yes" : "no")
                           << " suspended=" << (client.isSuspended() ? "yes" : "no")
                           << " pending=" << (unsigned)queue.getPendingScrobbleCount());
}

ScrobblePipeline::~ScrobblePipeline()
{
    shutdown();
}

void ScrobblePipeline::sendNowPlayingOnly(const TrackInfo& track, bool resend)
{
    if (core_api::is_shutting_down() || shuttingDown.load(std::memory_order_acquire))
        return;

    if (!client.isAuthenticated() || client.isSuspended())
    {
        removeNowPlayingStatus();
        return;
    }

    if (foo_scrobbler::settings::disableNowPlaying() || (nowPlayingShown && !resend))
        return;

    worker.postNowPlaying(track);
    nowPlayingShown = true;
}

void ScrobblePipeline::removeNowPlayingStatus()
{
    if (core_api::is_shutting_down() || shuttingDown.load(std::memory_order_acquire))
        return;

    if (!std::exchange(nowPlayingShown, false) || !client.isAuthenticated())
        return;

    worker.postNowPlaying(TrackInfo{});
}

void ScrobblePipeline::dispatchRetryIfDue(const char* reasonTag)
{
    if (core_api::is_shutting_down() || shuttingDown.load(std::memory_order_acquire))
        return;

    if (!client.isAuthenticated() || client.isSuspended())
        return;

    const std::time_t now = std::time(nullptr);
    const std::size_t pending = queue.getPendingScrobbleCount();
    const bool due = pending > 0 ? queue.hasDueScrobble(now) : false;

    FS_DEBUG(client.name() << " dispatch gate (" << reasonTag << "): due=" << (due ? "yes" : "no")
                           << " pending=" << (unsigned)pending);

    // Only dispatch if due and no worker is already running.
    if (due)
        worker.postDrain();
}

void ScrobblePipeline::onNowPlaying(const TrackInfo& track)
{
    if (core_api::is_shutting_down() || shuttingDown.load(std::memory_order_acquire))
        return;

    // Hard opt-out: NP disabled by prefs
    if (foo_scrobbler::settings::disableNowPlaying())
    {
        FS_DEBUG(client.name() << " NowPlaying disabled by prefs.");
        return;
    }

    // Retry queue first (if authenticated), then do Now Playing.
    dispatchRetryIfDue("onNowPlaying");

    if (!client.isAuthenticated() || client.isSuspended())
        return;

    worker.postNowPlaying(track);
    nowPlayingShown = true;
}

void ScrobblePipeline::refreshPendingMetadata(std::uint64_t id, const TrackInfo& track)
{
    queue.refreshPendingScrobbleMetadata(id, track);
}

std::uint64_t ScrobblePipeline::queueScrobble(const TrackInfo& track, double playbackSeconds,
                                              std::time_t startWallclock, bool refreshOnSubmit, std::uint64_t id)
{
    if (!hasAccount() || client.isSuspended() || (id && id == lastQueuedId))
        return 0;

    return lastQueuedId = queue.queueScrobbleForRetry(track, playbackSeconds, refreshOnSubmit, startWallclock, id);
}

void ScrobblePipeline::retryAsync()
{
    if (core_api::is_shutting_down())
        return;

    worker.postDrain();
}

void ScrobblePipeline::handleInvalidSessionOnce()
{
    if (core_api::is_shutting_down() || shuttingDown.load())
        return;

    if (invalidSessionHandled.exchange(true))
        return;

    FS_INFO(client.name() << " invalid session detected. Clearing auth once.");

    worker.postInvalidSession(); // block side-effects immediately (thread-safe)

    fb2k::inMainThread(
        [this]
        {
            if (shuttingDown.load())
                return;
            const std::string error = client.sessionError();
            client.logout();
            popup_message::g_show(PFC_string_formatter()
                                      << "Your " << client.name() << " session is no longer valid.\n"
                                      << error.c_str() << (error.empty() ? "" : "\n")
                                      << "Please authenticate again from Preferences > Tools > Foo Scrobbler.",
                                  "Foo Scrobbler");
        });
}

void ScrobblePipeline::clearQueue()
{
    queue.clearAll();
}

void ScrobblePipeline::resetInvalidSessionHandling()
{
    invalidSessionHandled.store(false);
}

void ScrobblePipeline::onAuthenticationRecovered()
{
    // Lift invalid-session backoff ONLY
    resetInvalidSessionHandling();
    startWorker();
    worker.postAuthRecovered();
}

void ScrobblePipeline::shutdown()
{
    // idempotent
    if (shuttingDown.exchange(true))
        return;

    worker.stop();
}
