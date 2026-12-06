//
//  lastfm_queue.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_queue.h"
#include "debug.h"

#include <foobar2000/SDK/foobar2000.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>
#include <vector>
#include <cstdint>
#include <random>
#include <cctype>
#include <cerrno>
#include <atomic>
#include <utility>

namespace
{
static const GUID GUID_CFG_LASTFM_PENDING_SCROBBLES = {
    0x9b3b2c41, 0x4c2d, 0x4d8f, {0x9a, 0xa1, 0x1e, 0x37, 0x5b, 0x6a, 0x82, 0x19}};

static const GUID GUID_CFG_LASTFM_DRAIN_COOLDOWN_SECS = {
    0xad4ee3df, 0x0091, 0x4bc9, {0x8b, 0x31, 0x68, 0xa8, 0x09, 0x35, 0x2c, 0x46}};

static const GUID GUID_CFG_LASTFM_DRAIN_ENABLED = {
    0xff0d2adc, 0x0e4b, 0x436a, {0x88, 0xa2, 0x44, 0x98, 0x5c, 0x66, 0x83, 0xe5}};

static const GUID GUID_CFG_LASTFM_DAILY_BUDGET = {
    0x98b413ba, 0xfd05, 0x47c2, {0xb6, 0x5a, 0x94, 0xe4, 0xc1, 0x69, 0x81, 0x13}};

static const GUID GUID_CFG_LASTFM_SCROBBLES_TODAY = {
    0x1f309229, 0x43df, 0x44f4, {0xaf, 0x42, 0x68, 0x63, 0xc6, 0xb4, 0x6f, 0x11}};

static const GUID GUID_CFG_LASTFM_DAY_STAMP = {
    0xb9d93960, 0x37ab, 0x4bd5, {0x89, 0xb1, 0x9d, 0xd3, 0x09, 0x73, 0xea, 0xbd}};

// Last.fm accepts at most 50 scrobbles per track.scrobble request.
static constexpr size_t K_MAX_DISPATCH_BATCH = 50;

// Small backlogs can borrow backed-off temporary-error-ish items to fill a batch.
static constexpr size_t K_BACKOFF_BORROW_QUEUE_LIMIT = 65;

// Linear backoff: 60s, 120s, 180s… capped
static constexpr int K_RETRY_STEP_SECONDS = 60;
static constexpr int K_RETRY_MAX_SECONDS = 60 * 60; // 1h cap
static constexpr int K_RATE_LIMIT_COOLDOWN_SECONDS = 6 * 60;
static constexpr int K_IGNORED_CODE_DAILY_LIMIT = 5;

static cfg_string cfgLastfmPendingScrobbles(GUID_CFG_LASTFM_PENDING_SCROBBLES, "");

static cfg_int cfgLastfmDrainCooldownSeconds(GUID_CFG_LASTFM_DRAIN_COOLDOWN_SECS,
                                             360 // 6 minutes
);

static cfg_int cfgLastfmDrainEnabled(GUID_CFG_LASTFM_DRAIN_ENABLED,
                                     1 // enabled by default
);

static cfg_int cfgLastfmDailyBudget(GUID_CFG_LASTFM_DAILY_BUDGET,
                                    900 // default to revise if needed
);

static cfg_int cfgLastfmScrobblesToday(GUID_CFG_LASTFM_SCROBBLES_TODAY, 0);

static cfg_int cfgLastfmDayStamp(GUID_CFG_LASTFM_DAY_STAMP, 0);

static std::uint64_t nextQueueId()
{
    static std::uint64_t base = []() -> std::uint64_t
    {
        std::random_device rd;
        const std::uint64_t hi = static_cast<std::uint64_t>(rd());
        const std::uint64_t lo = static_cast<std::uint64_t>(rd());
        std::uint64_t v = (hi << 32) ^ lo;
        if (v == 0)
            v = 0x9e3779b97f4a7c15ull; // non-zero fallback
        return v;
    }();

    static std::atomic<std::uint64_t> seq{0};
    const std::uint64_t s = seq.fetch_add(1) + 1;
    const std::uint64_t id = base ^ (s * 0x9e3779b97f4a7c15ull);
    return id ? id : 1;
}

static bool lastfmDailyBudgetExhausted(const LastfmQueue::Store& store, const std::function<bool()>& isShuttingDown)
{
    if (isShuttingDown && isShuttingDown())
        return true; // treat as exhausted during shutdown: do nothing

    const std::time_t now = std::time(nullptr);
    std::tm tmNow{};
#if defined(_WIN32)
    localtime_s(&tmNow, &now);
#else
    localtime_r(&now, &tmNow);
#endif

    const int todayStamp = (tmNow.tm_year + 1900) * 10000 + (tmNow.tm_mon + 1) * 100 + tmNow.tm_mday;

    if (store.dayStamp.get() != todayStamp)
    {
        if (isShuttingDown && isShuttingDown())
            return true;

        store.dayStamp.set(todayStamp);
        store.scrobblesToday.set(0);
    }

    const int64_t dailyBudget = static_cast<int64_t>(store.dailyBudget.get());
    const int64_t todayCount = static_cast<int64_t>(store.scrobblesToday.get());
    if (dailyBudget > 0 && todayCount >= dailyBudget)
        return true;

    return false;
}
} // namespace

std::string LastfmQueue::escapeField(const std::string& in)
{
    std::string out;
    out.reserve(in.size());

    for (char c : in)
    {
        switch (c)
        {
        case '\\':
            out += "\\\\";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            out += c;
            break;
        }
    }

    return out;
}

std::string LastfmQueue::unescapeField(const std::string& in)
{
    std::string out;
    out.reserve(in.size());

    for (size_t i = 0; i < in.size(); ++i)
    {
        if (in[i] == '\\' && i + 1 < in.size())
        {
            char n = in[i + 1];
            switch (n)
            {
            case '\\':
                out += '\\';
                ++i;
                continue;
            case 't':
                out += '\t';
                ++i;
                continue;
            case 'n':
                out += '\n';
                ++i;
                continue;
            case 'r':
                out += '\r';
                ++i;
                continue;
            default:
                break;
            }
        }
        out += in[i];
    }

    return out;
}

std::string LastfmQueue::serializeScrobble(const QueuedScrobble& q)
{
    std::string out;
    out += escapeField(q.artist);
    out += '\t';
    out += escapeField(q.title);
    out += '\t';
    out += escapeField(q.album);
    out += '\t';
    out += escapeField(q.albumArtist);
    out += '\t';
    out += std::to_string(q.durationSeconds);
    out += '\t';
    out += std::to_string(q.playbackSeconds);
    out += '\t';
    out += std::to_string((long long)q.startTimestamp);
    out += '\t';
    out += q.refreshOnSubmit ? "1" : "0";
    out += '\t';
    out += std::to_string(q.retryCount);
    out += '\t';
    out += std::to_string((long long)q.nextRetryTimestamp);
    out += '\t';
    out += std::to_string((unsigned long long)q.id);
    out += '\t';
    out += std::to_string(q.otherErrorCount);
    out += '\t';
    out += escapeField(q.mbid);
    return out;
}

void LastfmQueue::ensureCacheLoadedLocked() const
{
    if (cacheLoaded_)
        return;

    cache_.clear();

    pfc::string8 raw = store_.pending.get();
    const char* data = raw.c_str();
    if (!data || !*data)
    {
        cacheLoaded_ = true;
        return;
    }

    const char* line = data;

    // Require a known queue header. Headerless legacy queues are no longer supported.
    {
        const char* nl = std::strchr(line, '\n');
        const std::string first = nl ? std::string(line, nl - line) : std::string(line);

        if (first == LastfmQueue::QUEUE_VERSION || first == "#FSQ1")
        {
            line = nl ? (nl + 1) : (line + first.size());
        }
        else
        {
            const bool hasUnsupportedHeader = !first.empty() && first[0] == '#';
            const char* const message =
                hasUnsupportedHeader
                    ? "queue: unsupported persisted queue version; ignoring pending scrobbles."
                    : "queue: headerless legacy persisted queue is no longer supported; ignoring pending scrobbles.";

            LFM_INFO(client.name() << " " << message);

            cacheLoaded_ = true;
            return;
        }
    }

    while (*line)
    {
        const char* end = std::strchr(line, '\n');
        std::string row = end ? std::string(line, end - line) : std::string(line);
        line = end ? end + 1 : line + row.size();

        if (row.empty())
            continue;

        std::vector<std::string> parts;
        size_t pos = 0;
        while (true)
        {
            size_t tab = row.find('\t', pos);
            if (tab == std::string::npos)
            {
                parts.push_back(row.substr(pos));
                break;
            }
            parts.push_back(row.substr(pos, tab - pos));
            pos = tab + 1;
        }

        if (parts.size() < 11)
            continue;

        QueuedScrobble q;
        q.artist = unescapeField(parts[0]);
        q.title = unescapeField(parts[1]);
        q.album = unescapeField(parts[2]);
        q.albumArtist = unescapeField(parts[3]);
        q.durationSeconds = std::atof(parts[4].c_str());
        q.playbackSeconds = std::atof(parts[5].c_str());
        q.startTimestamp = static_cast<std::time_t>(std::atoll(parts[6].c_str()));
        q.refreshOnSubmit = (parts[7] == "1");
        q.retryCount = std::atoi(parts[8].c_str());
        q.nextRetryTimestamp = static_cast<std::time_t>(std::atoll(parts[9].c_str()));
        q.id = static_cast<std::uint64_t>(std::strtoull(parts[10].c_str(), nullptr, 10));
        q.otherErrorCount = (parts.size() >= 12) ? std::atoi(parts[11].c_str()) : 0;
        q.mbid = (parts.size() >= 13) ? unescapeField(parts[12]) : "";

        if (q.otherErrorCount < 0)
            q.otherErrorCount = 0;
        else if (q.otherErrorCount > 100)
            q.otherErrorCount = 100;

        if (q.id == 0)
            continue;
        if (q.artist.empty() || q.title.empty())
            continue;
        if (q.startTimestamp <= 0)
            continue;

        cache_.push_back(q);
    }

    cacheLoaded_ = true;
}

void LastfmQueue::saveCacheLocked()
{
    pfc::string8 raw;
    raw += LastfmQueue::QUEUE_VERSION;
    raw += "\n";

    for (const auto& q : cache_)
    {
        raw += serializeScrobble(q).c_str();
        raw += "\n";
    }

    store_.pending.set(raw);
    cacheLoaded_ = true;
}

LastfmQueue::RetryUpdate LastfmQueue::makeFailureRetryUpdate(const QueuedScrobble& q, LastfmScrobbleResult result,
                                                             std::time_t nowSchedule, const IScrobbleApi& client)
{
    RetryUpdate u;
    u.id = q.id;
    u.newOtherErrorCount = q.otherErrorCount;
    u.newRetryCount = std::min(q.retryCount + 1, 100);

    if (result == LastfmScrobbleResult::RATE_LIMITED)
    {
        u.newRetryCount = q.retryCount;
        u.newOtherErrorCount = 0;
        u.newNextRetryTimestamp = q.nextRetryTimestamp;
        return u;
    }

    if (result == LastfmScrobbleResult::TEMPORARY_ERROR)
    {
        u.newOtherErrorCount = 0;
    }
    else
    {
        u.newOtherErrorCount = q.otherErrorCount + 1;

        if (u.newOtherErrorCount >= 5)
        {
            u.remove = true;
            const char* reason = result == LastfmScrobbleResult::OTHER_ERROR ? "OTHER_ERRORs" : "unknown errors";
            LFM_INFO(client.name() << " queue: dropping scrobble after repeated " << reason << ": " << q.artist.c_str()
                                   << " - " << q.title.c_str() << " (otherErrorCount=" << u.newOtherErrorCount << ")");
        }
    }

    if (!u.remove)
    {
        u.newNextRetryTimestamp = nowSchedule + std::min(u.newRetryCount * K_RETRY_STEP_SECONDS, K_RETRY_MAX_SECONDS);
    }

    return u;
}

LastfmQueue::DispatchOutcome
LastfmQueue::dispatchSinglesAndBuildRetryUpdates(const std::vector<QueuedScrobble>& snapshot, unsigned maxToAttempt,
                                                 const std::function<bool()>& isShuttingDown, IScrobbleApi& client,
                                                 const std::function<void()>& onInvalidSession, cfg_int& scrobblesToday,
                                                 int64_t dailyBudget, abort_callback& abort)
{
    const std::time_t nowCheck = std::time(nullptr);

    DispatchOutcome out;
    out.updates.reserve(maxToAttempt);

    bool invalidSessionSeen = false;
    unsigned attempted = 0;

    for (const auto& q : snapshot)
    {
        if (invalidSessionSeen || attempted >= maxToAttempt)
            break;

        if (q.nextRetryTimestamp > 0 && q.nextRetryTimestamp > nowCheck)
            continue;

        if (q.artist.empty() || q.title.empty())
        {
            LFM_INFO(client.name() << " queue: pending still invalid metadata, deferring.");
            continue;
        }

        ++attempted;

        if (isShuttingDown && isShuttingDown())
            break;

        LastfmTrackInfo t;
        t.artist = q.artist;
        t.title = q.title;
        t.album = q.album;
        t.albumArtist = q.albumArtist;
        t.mbid = q.mbid;
        t.durationSeconds = q.durationSeconds;

        LastfmTrackOutcome outcome;
        auto res = client.scrobble(t, q.playbackSeconds, q.startTimestamp, abort, &outcome);

        RetryUpdate u;
        u.id = q.id;

        if (res == LastfmScrobbleResult::SUCCESS)
        {
            if (!outcome.accepted)
            {
                const bool dailyLimit = outcome.ignoredCode == K_IGNORED_CODE_DAILY_LIMIT;

                LFM_INFO(client.name() << " queue: refused (code " << outcome.ignoredCode << ") " << q.artist.c_str()
                                       << " - " << q.title.c_str() << ": " << outcome.ignoredText.c_str()
                                       << (dailyLimit ? " [kept]" : " [dropped]"));

                if (dailyLimit)
                {
                    out.rateLimited = true;
                    out.cooldownSeconds = K_RETRY_MAX_SECONDS;
                    break;
                }
            }

            u.remove = true;
            out.updates.push_back(u);

            if (isShuttingDown && isShuttingDown())
                break;

            if (!outcome.accepted)
                continue;

            scrobblesToday.set(scrobblesToday.get() + 1);

            if (dailyBudget > 0 && scrobblesToday.get() >= dailyBudget)
                break;

            continue;
        }

        if (res == LastfmScrobbleResult::INVALID_SESSION)
        {
            invalidSessionSeen = true;

            if (onInvalidSession)
                onInvalidSession();
            break;
        }

        const std::time_t nowSchedule = std::time(nullptr);

        u = makeFailureRetryUpdate(q, res, nowSchedule, client);
        if (res == LastfmScrobbleResult::RATE_LIMITED)
        {
            out.updates.push_back(u);
            out.rateLimited = true;
            break;
        }

        out.updates.push_back(u);
    }

    return out;
}

LastfmQueue::DispatchOutcome
LastfmQueue::dispatchAndBuildRetryUpdates(const std::vector<QueuedScrobble>& snapshot, unsigned maxToAttempt,
                                          const std::function<bool()>& isShuttingDown, IScrobbleApi& client,
                                          const std::function<void()>& onInvalidSession, cfg_int& scrobblesToday,
                                          int64_t dailyBudget, abort_callback& abort)
{
    const std::time_t nowCheck = std::time(nullptr);
    std::vector<const QueuedScrobble*> batch;
    batch.reserve(maxToAttempt);
    const bool smallQueueBackoffBorrow = snapshot.size() <= K_BACKOFF_BORROW_QUEUE_LIMIT;
    bool hasTrueDue = false;

    // First pass: collect genuinely due scrobbles only.
    for (const auto& q : snapshot)
    {
        if (batch.size() >= maxToAttempt)
            break;

        if (q.nextRetryTimestamp > 0 && q.nextRetryTimestamp > nowCheck)
            continue;

        if (q.artist.empty() || q.title.empty())
        {
            LFM_INFO(client.name() << " queue: pending still invalid metadata, deferring.");
            continue;
        }

        hasTrueDue = true;
        batch.push_back(&q);
    }

    // Second pass: for small queues, fill spare batch slots with backed-off items
    // that have not accumulated OTHER_ERRORs. This does not change hasDueScrobble(),
    // so backoff still controls when a drain wakes up in the first place.
    if (hasTrueDue && smallQueueBackoffBorrow && batch.size() < maxToAttempt)
    {
        for (const auto& q : snapshot)
        {
            if (batch.size() >= maxToAttempt)
                break;

            const bool backedOff = q.nextRetryTimestamp > 0 && q.nextRetryTimestamp > nowCheck;
            if (!backedOff || q.otherErrorCount != 0)
                continue;

            if (q.artist.empty() || q.title.empty())
                continue;

            batch.push_back(&q);
        }
    }

    DispatchOutcome out;
    out.updates.reserve(batch.size());

    if (batch.empty())
        return out;

    if (isShuttingDown && isShuttingDown())
        return out;

    std::vector<LastfmScrobbleRequest> requests;
    requests.reserve(batch.size());

    for (const QueuedScrobble* q : batch)
    {
        LastfmScrobbleRequest request;
        request.track.artist = q->artist;
        request.track.title = q->title;
        request.track.album = q->album;
        request.track.albumArtist = q->albumArtist;
        request.track.mbid = q->mbid;
        request.track.durationSeconds = q->durationSeconds;
        request.playbackSeconds = q->playbackSeconds;
        request.startTimestamp = q->startTimestamp;
        requests.push_back(std::move(request));
    }

    std::vector<LastfmTrackOutcome> outcomes;
    const LastfmScrobbleResult batchResult = client.scrobbleBatch(requests, abort, &outcomes);

    if (batchResult == LastfmScrobbleResult::SUCCESS)
    {
        const bool perTrack = outcomes.size() == batch.size();
        int acceptedCount = 0;
        bool dailyLimitHit = false;

        for (std::size_t i = 0; i < batch.size(); ++i)
        {
            const QueuedScrobble* q = batch[i];

            if (perTrack && !outcomes[i].accepted)
            {
                const bool dailyLimit = outcomes[i].ignoredCode == K_IGNORED_CODE_DAILY_LIMIT;

                LFM_INFO(client.name() << " queue: refused (code " << outcomes[i].ignoredCode << ") "
                                       << q->artist.c_str() << " - " << q->title.c_str() << ": "
                                       << outcomes[i].ignoredText.c_str() << (dailyLimit ? " [kept]" : " [dropped]"));

                if (dailyLimit)
                {
                    dailyLimitHit = true;
                    continue;
                }
            }
            else
                ++acceptedCount;

            RetryUpdate u;
            u.id = q->id;
            u.remove = true;
            out.updates.push_back(u);
        }

        if (dailyLimitHit)
        {
            out.rateLimited = true;
            out.cooldownSeconds = K_RETRY_MAX_SECONDS;
        }

        if (isShuttingDown && isShuttingDown())
            return out;

        scrobblesToday.set(scrobblesToday.get() + acceptedCount);
        return out;
    }

    if (batchResult == LastfmScrobbleResult::INVALID_SESSION)
    {
        if (onInvalidSession)
            onInvalidSession();
        return out;
    }

    if (batchResult == LastfmScrobbleResult::OTHER_ERROR)
    {
        LFM_INFO(client.name() << " queue: batch scrobble returned OTHER_ERROR, falling back to singles for count="
                               << (unsigned)batch.size());
        return dispatchSinglesAndBuildRetryUpdates(snapshot, maxToAttempt, isShuttingDown, client, onInvalidSession,
                                                   scrobblesToday, dailyBudget, abort);
    }

    const std::time_t nowSchedule = std::time(nullptr);

    for (const QueuedScrobble* q : batch)
    {
        RetryUpdate u = makeFailureRetryUpdate(*q, batchResult, nowSchedule, client);
        if (batchResult == LastfmScrobbleResult::RATE_LIMITED)
            out.rateLimited = true;

        out.updates.push_back(u);
    }

    return out;
}

void LastfmQueue::mergeRetryUpdates(std::vector<QueuedScrobble>& latest, const std::vector<RetryUpdate>& updates)
{
    for (const auto& u : updates)
    {
        for (auto it = latest.begin(); it != latest.end();)
        {
            if (it->id != u.id)
            {
                ++it;
                continue;
            }

            if (u.remove)
                it = latest.erase(it);
            else
            {
                it->retryCount = u.newRetryCount;
                it->otherErrorCount = u.newOtherErrorCount;
                it->nextRetryTimestamp = u.newNextRetryTimestamp;
                ++it;
            }

            break;
        }
    }
}

LastfmQueue::LastfmQueue(IScrobbleApi& client, Store store, std::function<void()> onInvalidSession)
    : client(client), onInvalidSession(std::move(onInvalidSession)), store_(store)
{
}

LastfmQueue::Store LastfmQueue::defaultStore()
{
    return {cfgLastfmPendingScrobbles, cfgLastfmDailyBudget, cfgLastfmScrobblesToday, cfgLastfmDayStamp};
}

void LastfmQueue::refreshPendingScrobbleMetadata(std::uint64_t id, const LastfmTrackInfo& track)
{
    if (id == 0)
        return;

    std::lock_guard<std::mutex> lock(mutex);
    ensureCacheLoadedLocked();

    for (auto it = cache_.rbegin(); it != cache_.rend(); ++it)
    {
        if (it->id != id)
            continue;

        LFM_DEBUG(client.name() << " queue: refresh metadata");

        // Only overwrite with non-empty values
        if (!track.artist.empty())
            it->artist = track.artist;
        if (!track.title.empty())
            it->title = track.title;
        if (!track.album.empty())
            it->album = track.album;
        if (!track.albumArtist.empty())
            it->albumArtist = track.albumArtist;
        if (!track.mbid.empty())
            it->mbid = track.mbid;
        if (track.durationSeconds > 0.0)
            it->durationSeconds = track.durationSeconds;

        saveCacheLocked();
        return;
    }
}

std::uint64_t LastfmQueue::queueScrobbleForRetry(const LastfmTrackInfo& track, double playbackSeconds,
                                                 bool refreshOnSubmit, std::time_t startTimestamp, std::uint64_t id)
{
    if (track.artist.empty() || track.title.empty())
        return 0;

    QueuedScrobble q;
    q.artist = track.artist;
    q.title = track.title;
    q.album = track.album;
    q.albumArtist = track.albumArtist;
    q.mbid = track.mbid;
    q.durationSeconds = track.durationSeconds;
    q.playbackSeconds = playbackSeconds;
    q.startTimestamp = startTimestamp;
    q.refreshOnSubmit = refreshOnSubmit;
    q.id = id ? id : nextQueueId();
    q.otherErrorCount = 0;

    std::lock_guard<std::mutex> lock(mutex);
    ensureCacheLoadedLocked();
    cache_.push_back(q);
    saveCacheLocked();

    LFM_DEBUG(client.name() << " queue: stored scrobble, pending=" << (unsigned)cache_.size());

    return q.id;
}

void LastfmQueue::enterRateLimitCooldownLocked(std::time_t now, std::time_t cooldownSeconds)
{
    if (cooldownSeconds <= 0)
        cooldownSeconds = K_RATE_LIMIT_COOLDOWN_SECONDS;

    const std::time_t until = now + cooldownSeconds;
    if (until > rateLimitedUntil_)
        rateLimitedUntil_ = until;

    if (!rateLimitLogged_)
    {
        LFM_INFO(client.name() << " queue: pausing retries for " << static_cast<long long>(cooldownSeconds) << "s.");
        rateLimitLogged_ = true;
    }
}

bool LastfmQueue::isRateLimitedLocked(std::time_t now)
{
    if (rateLimitedUntil_ <= 0)
        return false;

    if (now >= rateLimitedUntil_)
    {
        rateLimitedUntil_ = 0;
        rateLimitLogged_ = false;
        return false;
    }

    return true;
}

void LastfmQueue::retryQueuedScrobbles(abort_callback& abort)
{
    if (core_api::is_shutting_down())
        return;

    auto isShuttingDown = [this]() -> bool { return shuttingDown_ && shuttingDown_->load(std::memory_order_acquire); };

    // IMPORTANT: do NOT touch cfg_* during shutdown, ever.
    if (isShuttingDown())
        return;

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (isRateLimitedLocked(std::time(nullptr)))
            return;
    }

    if (lastfmDailyBudgetExhausted(store_, isShuttingDown))
        return;

    const int64_t dailyBudget = static_cast<int64_t>(store_.dailyBudget.get());
    const int64_t todayCount = static_cast<int64_t>(store_.scrobblesToday.get());

    int64_t remaining = (dailyBudget > 0) ? (dailyBudget - todayCount) : INT64_MAX;
    remaining = std::max<int64_t>(0, remaining);

    if (dailyBudget > 0 && remaining <= 0)
        return;

    const unsigned maxToAttempt = (dailyBudget > 0)
                                      ? (unsigned)std::min<int64_t>((int64_t)K_MAX_DISPATCH_BATCH, remaining)
                                      : (unsigned)K_MAX_DISPATCH_BATCH;

    std::vector<QueuedScrobble> snapshot;
    {
        std::lock_guard<std::mutex> lock(mutex);
        ensureCacheLoadedLocked();
        snapshot = cache_;
    }

    if (snapshot.empty())
        return;

    const auto dispatch = dispatchAndBuildRetryUpdates(snapshot, maxToAttempt, isShuttingDown, client, onInvalidSession,
                                                       store_.scrobblesToday, dailyBudget, abort);

    if (isShuttingDown())
        return;

    if (dispatch.rateLimited)
    {
        std::lock_guard<std::mutex> lock(mutex);
        enterRateLimitCooldownLocked(std::time(nullptr), dispatch.cooldownSeconds);
    }

    if (dispatch.updates.empty())
        return;

    if (isShuttingDown())
        return;

    std::lock_guard<std::mutex> lock(mutex);
    ensureCacheLoadedLocked();
    mergeRetryUpdates(cache_, dispatch.updates);

    if (isShuttingDown())
        return;

    saveCacheLocked();
    LFM_DEBUG(client.name() << " queue: merge-save done, pending=" << (unsigned)cache_.size());
}

std::size_t LastfmQueue::getPendingScrobbleCount() const
{
    std::lock_guard<std::mutex> lock(mutex);
    ensureCacheLoadedLocked();
    return cache_.size();
}

bool LastfmQueue::hasDueScrobble(std::time_t now)
{
    if (lastfmDailyBudgetExhausted(store_, {}))
        return false;

    std::lock_guard<std::mutex> lock(mutex);
    ensureCacheLoadedLocked();
    if (isRateLimitedLocked(now))
        return false;

    for (const auto& q : cache_)
        if (q.nextRetryTimestamp == 0 || q.nextRetryTimestamp <= now)
            return true;
    return false;
}

void LastfmQueue::clearAll()
{
    std::lock_guard<std::mutex> lock(mutex);
    cache_.clear();
    cacheLoaded_ = true;
    saveCacheLocked();
    rateLimitedUntil_ = 0;
    rateLimitLogged_ = false;
    LFM_INFO(client.name() << " queue: cleared all pending scrobbles.");
}

bool LastfmQueue::drainEnabled()
{
    return cfgLastfmDrainEnabled.get() != 0;
}

std::chrono::seconds LastfmQueue::drainCooldown()
{
    int64_t cooldown = cfgLastfmDrainCooldownSeconds.get();

    if (cooldown < 0)
        cooldown = 0;
    else if (cooldown > K_RETRY_MAX_SECONDS)
        cooldown = K_RETRY_MAX_SECONDS;

    return std::chrono::seconds(cooldown);
}
