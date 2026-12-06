//
//  lastfm_scrobbler.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_scrobbler.h"
#include "lastfm_settings.h"
#include "lastfm_state.h"
#include "debug.h"

#include <foobar2000/SDK/main_thread_callback.h>
#include <foobar2000/SDK/popup_message.h>

#include <ctime>
#include <thread>
#include <chrono>

LastfmScrobbler::LastfmScrobbler(IScrobbleApi& client, LastfmQueue::Store store)
    : client(client), queue(client, store, [this]() { handleInvalidSessionOnce(); }),
      worker(
          client, queue,
          []
          {
              LastfmWorker::Config c;
              c.drainEnabled = &LastfmQueue::drainEnabled;
              c.drainMinInterval = LastfmQueue::drainCooldown();
              return c;
          }(),
          [this]() { handleInvalidSessionOnce(); })
{
    queue.setShuttingDownFlag(&shuttingDown);
    if (client.isAuthenticated())
        startWorker();
}

void LastfmScrobbler::startWorker()
{
    if (shuttingDown.load(std::memory_order_acquire) || !worker.start())
        return;

    LFM_DEBUG(client.name() << " startup: authenticated=" << (client.isAuthenticated() ? "yes" : "no")
                            << " suspended=" << (client.isSuspended() ? "yes" : "no")
                            << " pending=" << (unsigned)queue.getPendingScrobbleCount());
}

LastfmScrobbler::~LastfmScrobbler()
{
    shutdown();
}

bool LastfmScrobbler::sendNowPlayingOnly(const LastfmTrackInfo& track)
{
    if (core_api::is_shutting_down() || shuttingDown.load(std::memory_order_acquire))
        return false;

    if (!client.isAuthenticated() || client.isSuspended())
        return false;

    if (lastfm::settings::disableNowPlaying())
        return false;

    worker.postNowPlaying(track);
    return true;
}

void LastfmScrobbler::removeNowPlayingStatus()
{
    if (core_api::is_shutting_down() || shuttingDown.load(std::memory_order_acquire))
        return;

    if (!client.isAuthenticated())
        return;

    worker.postNowPlaying(LastfmTrackInfo{});
}

void LastfmScrobbler::dispatchRetryIfDue(const char* reasonTag)
{
    if (core_api::is_shutting_down() || shuttingDown.load(std::memory_order_acquire))
        return;

    if (!client.isAuthenticated() || client.isSuspended())
        return;

    const std::time_t now = std::time(nullptr);
    const std::size_t pending = queue.getPendingScrobbleCount();
    const bool due = pending > 0 ? queue.hasDueScrobble(now) : false;

    LFM_DEBUG(client.name() << " dispatch gate (" << reasonTag << "): due=" << (due ? "yes" : "no")
                            << " pending=" << (unsigned)pending);

    // Only dispatch if due and no worker is already running.
    if (due)
        worker.postDrain();
}

bool LastfmScrobbler::onNowPlaying(const LastfmTrackInfo& track)
{
    if (core_api::is_shutting_down() || shuttingDown.load(std::memory_order_acquire))
        return false;

    // Hard opt-out: NP disabled by prefs
    if (lastfm::settings::disableNowPlaying())
    {
        LFM_DEBUG(client.name() << " NowPlaying disabled by prefs.");
        return false;
    }

    // Retry queue first (if authenticated), then do Now Playing.
    dispatchRetryIfDue("onNowPlaying");

    if (!client.isAuthenticated() || client.isSuspended())
        return false;

    worker.postNowPlaying(track);
    return true;
}

void LastfmScrobbler::refreshPendingMetadata(std::uint64_t id, const LastfmTrackInfo& track)
{
    queue.refreshPendingScrobbleMetadata(id, track);
}

std::uint64_t LastfmScrobbler::queueScrobble(const LastfmTrackInfo& track, double playbackSeconds,
                                             std::time_t startWallclock, bool refreshOnSubmit, std::uint64_t id)
{
    if (!client.isAuthenticated() || client.isSuspended())
        return 0;

    return queue.queueScrobbleForRetry(track, playbackSeconds, refreshOnSubmit, startWallclock, id);
}

void LastfmScrobbler::retryAsync()
{
    if (core_api::is_shutting_down())
        return;

    worker.postDrain();
}

void LastfmScrobbler::handleInvalidSessionOnce()
{
    if (core_api::is_shutting_down() || shuttingDown.load())
        return;

    if (invalidSessionHandled.exchange(true))
        return;

    LFM_INFO(client.name() << " invalid session detected. Clearing auth once.");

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

void LastfmScrobbler::clearQueue()
{
    queue.clearAll();
}

void LastfmScrobbler::resetInvalidSessionHandling()
{
    invalidSessionHandled.store(false);
}

void LastfmScrobbler::onAuthenticationRecovered()
{
    // Lift invalid-session backoff ONLY
    resetInvalidSessionHandling();
    startWorker();
    worker.postAuthRecovered();
}

void LastfmScrobbler::onAuthenticated(const LastfmAuthState& state)
{
    const pfc::string8 owner = lastfmGetQueueOwnerUsername();

    if (owner.is_empty())
    {
        lastfmSetQueueOwnerUsername(state.username.c_str());
    }
    else if (std::string(owner.c_str()) != state.username)
    {
        clearQueue();
        lastfmSetQueueOwnerUsername(state.username.c_str());
    }

    lastfmSetAuthState(state);

    onAuthenticationRecovered();
    retryAsync();
}

void LastfmScrobbler::shutdown()
{
    // idempotent
    if (shuttingDown.exchange(true))
        return;

    worker.stop();
}
