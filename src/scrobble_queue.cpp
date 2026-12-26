//
//  scrobble_queue.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "scrobble_queue.h"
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
static const GUID GUID_CFG_DRAIN_COOLDOWN_SECS = {
    0xad4ee3df, 0x0091, 0x4bc9, {0x8b, 0x31, 0x68, 0xa8, 0x09, 0x35, 0x2c, 0x46}};

static const GUID GUID_CFG_DRAIN_ENABLED = {
    0xff0d2adc, 0x0e4b, 0x436a, {0x88, 0xa2, 0x44, 0x98, 0x5c, 0x66, 0x83, 0xe5}};

// At most 50 scrobbles per batch request (Last.fm's track.scrobble limit).
static constexpr size_t K_MAX_DISPATCH_BATCH = 50;

// Small backlogs can borrow backed-off temporary-error-ish items to fill a batch.
static constexpr size_t K_BACKOFF_BORROW_QUEUE_LIMIT = 65;

// Linear backoff: 60s, 120s, 180s… capped
static constexpr int K_RETRY_STEP_SECONDS = 60;
static constexpr int K_RETRY_MAX_SECONDS = 60 * 60; // 1h cap
static constexpr int K_RATE_LIMIT_COOLDOWN_SECONDS = 6 * 60;
static constexpr int K_IGNORED_CODE_DAILY_LIMIT = 5;

static cfg_int cfgDrainCooldownSeconds(GUID_CFG_DRAIN_COOLDOWN_SECS,
                                       360 // 6 minutes
);

static cfg_int cfgDrainEnabled(GUID_CFG_DRAIN_ENABLED,
                               1 // enabled by default
);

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

static bool dailyBudgetExhausted(const ScrobbleQueue::Store& store, const std::function<bool()>& isShuttingDown)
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

std::string ScrobbleQueue::escapeField(const std::string& in)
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

std::string ScrobbleQueue::unescapeField(const std::string& in)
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

std::string ScrobbleQueue::serializeScrobble(const QueuedScrobble& q)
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
    out += '\t';
    out += escapeField(q.extraMbids);
    return out;
}

void ScrobbleQueue::ensureCacheLoadedLocked() const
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

        if (first == ScrobbleQueue::QUEUE_VERSION || first == "#FSQ1")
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

            FS_INFO(client.name() << " " << message);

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
        q.extraMbids = (parts.size() >= 14) ? unescapeField(parts[13]) : "";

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

void ScrobbleQueue::saveCacheLocked()
{
    pfc::string8 raw;
    raw += ScrobbleQueue::QUEUE_VERSION;
    raw += "\n";

    for (const auto& q : cache_)
    {
        raw += serializeScrobble(q).c_str();
        raw += "\n";
    }

    store_.pending.set(raw);
    cacheLoaded_ = true;
}

ScrobbleQueue::RetryUpdate ScrobbleQueue::makeFailureRetryUpdate(const QueuedScrobble& q, ScrobbleResult result,
                                                                 std::time_t nowSchedule, const IScrobbleApi& client)
{
    RetryUpdate u;
    u.id = q.id;
    u.newOtherErrorCount = q.otherErrorCount;
    u.newRetryCount = std::min(q.retryCount + 1, 100);

    if (result == ScrobbleResult::RATE_LIMITED)
    {
        u.newRetryCount = q.retryCount;
        u.newOtherErrorCount = 0;
        u.newNextRetryTimestamp = q.nextRetryTimestamp;
        return u;
    }

    if (result != ScrobbleResult::TEMPORARY_ERROR)
    {
        u.newOtherErrorCount = q.otherErrorCount + 1;

        if (u.newOtherErrorCount >= 5)
        {
            u.remove = true;
            const char* reason = result == ScrobbleResult::OTHER_ERROR ? "OTHER_ERRORs" : "unknown errors";
            FS_INFO(client.name() << " queue: dropping scrobble after repeated " << reason << ": " << q.artist.c_str()
                                  << " - " << q.title.c_str() << " (otherErrorCount=" << u.newOtherErrorCount << ")");
        }
    }

    if (!u.remove)
    {
        u.newNextRetryTimestamp = nowSchedule + std::min(u.newRetryCount * K_RETRY_STEP_SECONDS, K_RETRY_MAX_SECONDS);
    }

    return u;
}

ScrobbleQueue::DispatchOutcome
ScrobbleQueue::dispatchSinglesAndBuildRetryUpdates(const std::vector<QueuedScrobble>& snapshot, unsigned maxToAttempt,
                                                   const std::function<bool()>& isShuttingDown, IScrobbleApi& client,
                                                   const std::function<void()>& onInvalidSession,
                                                   cfg_int& scrobblesToday, int64_t dailyBudget, abort_callback& abort)
{
    const std::time_t nowCheck = std::time(nullptr);

    DispatchOutcome out;
    out.updates.reserve(maxToAttempt);

    bool invalidSessionSeen = false;
    bool anySuccess = false;
    unsigned attempted = 0;
    unsigned failedInRow = 0;

    for (const auto& q : snapshot)
    {
        if (invalidSessionSeen || attempted >= maxToAttempt)
            break;

        if (q.nextRetryTimestamp > 0 && q.nextRetryTimestamp > nowCheck)
            continue;

        if (q.artist.empty() || q.title.empty())
        {
            FS_INFO(client.name() << " queue: pending still invalid metadata, deferring.");
            continue;
        }

        ++attempted;

        if (isShuttingDown && isShuttingDown())
            break;

        TrackInfo t;
        t.artist = q.artist;
        t.title = q.title;
        t.album = q.album;
        t.albumArtist = q.albumArtist;
        t.mbid = q.mbid;
        t.extraMbids = q.extraMbids;
        t.durationSeconds = q.durationSeconds;

        TrackOutcome outcome;
        auto res = ScrobbleResult::TEMPORARY_ERROR;
        if (failedInRow < 3)
            res = client.scrobble(t, q.playbackSeconds, q.startTimestamp, abort, &outcome);
        failedInRow = res == ScrobbleResult::SUCCESS ? 0 : failedInRow + 1;
        anySuccess |= res == ScrobbleResult::SUCCESS;
        if (res == ScrobbleResult::OTHER_ERROR && !anySuccess)
            res = ScrobbleResult::TEMPORARY_ERROR;

        RetryUpdate u;
        u.id = q.id;

        if (res == ScrobbleResult::SUCCESS)
        {
            if (!outcome.accepted)
            {
                const bool dailyLimit = outcome.ignoredCode == K_IGNORED_CODE_DAILY_LIMIT;

                FS_INFO(client.name() << " queue: refused (code " << outcome.ignoredCode << ") " << q.artist.c_str()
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

        if (res == ScrobbleResult::INVALID_SESSION)
        {
            invalidSessionSeen = true;

            if (onInvalidSession)
                onInvalidSession();
            break;
        }

        const std::time_t nowSchedule = std::time(nullptr);

        u = makeFailureRetryUpdate(q, res, nowSchedule, client);
        if (failedInRow > 3)
            u.newRetryCount = q.retryCount;
        if (res == ScrobbleResult::RATE_LIMITED)
        {
            out.updates.push_back(u);
            out.rateLimited = true;
            break;
        }

        out.updates.push_back(u);
    }

    return out;
}

ScrobbleQueue::DispatchOutcome
ScrobbleQueue::dispatchAndBuildRetryUpdates(const std::vector<QueuedScrobble>& snapshot, unsigned maxToAttempt,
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
            FS_INFO(client.name() << " queue: pending still invalid metadata, deferring.");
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

    std::vector<ScrobbleRequest> requests;
    requests.reserve(batch.size());

    for (const QueuedScrobble* q : batch)
    {
        ScrobbleRequest request;
        request.track.artist = q->artist;
        request.track.title = q->title;
        request.track.album = q->album;
        request.track.albumArtist = q->albumArtist;
        request.track.mbid = q->mbid;
        request.track.extraMbids = q->extraMbids;
        request.track.durationSeconds = q->durationSeconds;
        request.playbackSeconds = q->playbackSeconds;
        request.startTimestamp = q->startTimestamp;
        requests.push_back(std::move(request));
    }

    std::vector<TrackOutcome> outcomes;
    const ScrobbleResult batchResult = client.scrobbleBatch(requests, abort, &outcomes);

    if (batchResult == ScrobbleResult::SUCCESS)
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

                FS_INFO(client.name() << " queue: refused (code " << outcomes[i].ignoredCode << ") "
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

    if (batchResult == ScrobbleResult::INVALID_SESSION)
    {
        if (onInvalidSession)
            onInvalidSession();
        return out;
    }

    if (batchResult == ScrobbleResult::OTHER_ERROR)
    {
        FS_INFO(client.name() << " queue: batch scrobble returned OTHER_ERROR, falling back to singles for count="
                              << (unsigned)batch.size());
        auto leastTriedFirst = snapshot;
        std::stable_sort(leastTriedFirst.begin(), leastTriedFirst.end(),
                         [](const auto& a, const auto& b) { return a.retryCount < b.retryCount; });
        return dispatchSinglesAndBuildRetryUpdates(leastTriedFirst, maxToAttempt, isShuttingDown, client,
                                                   onInvalidSession, scrobblesToday, dailyBudget, abort);
    }

    const std::time_t nowSchedule = std::time(nullptr);

    for (const QueuedScrobble* q : batch)
    {
        RetryUpdate u = makeFailureRetryUpdate(*q, batchResult, nowSchedule, client);
        if (batchResult == ScrobbleResult::RATE_LIMITED)
            out.rateLimited = true;

        out.updates.push_back(u);
    }

    return out;
}

void ScrobbleQueue::mergeRetryUpdates(std::vector<QueuedScrobble>& latest, const std::vector<RetryUpdate>& updates)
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

ScrobbleQueue::ScrobbleQueue(IScrobbleApi& client, Store store, std::function<void()> onInvalidSession)
    : client(client), onInvalidSession(std::move(onInvalidSession)), store_(store)
{
}

void ScrobbleQueue::refreshPendingScrobbleMetadata(std::uint64_t id, const TrackInfo& track)
{
    if (id == 0)
        return;

    std::lock_guard<std::mutex> lock(mutex);
    ensureCacheLoadedLocked();

    for (auto it = cache_.rbegin(); it != cache_.rend(); ++it)
    {
        if (it->id != id)
            continue;

        if (track.artist.empty())
        {
            FS_DEBUG(client.name() << " queue: scrobble withdrawn");
            cache_.erase(std::next(it).base());
            saveCacheLocked();
            return;
        }

        FS_DEBUG(client.name() << " queue: refresh metadata");

        it->artist = track.artist;
        it->title = track.title;
        it->album = track.album;
        it->albumArtist = track.albumArtist;
        it->mbid = track.mbid;
        it->extraMbids = track.extraMbids;
        if (track.durationSeconds > 0.0)
            it->durationSeconds = track.durationSeconds;

        saveCacheLocked();
        return;
    }
}

std::uint64_t ScrobbleQueue::queueScrobbleForRetry(const TrackInfo& track, double playbackSeconds, bool refreshOnSubmit,
                                                   std::time_t startTimestamp, std::uint64_t id)
{
    if (track.artist.empty() || track.title.empty())
        return 0;

    QueuedScrobble q;
    q.artist = track.artist;
    q.title = track.title;
    q.album = track.album;
    q.albumArtist = track.albumArtist;
    q.mbid = track.mbid;
    q.extraMbids = track.extraMbids;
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

    FS_DEBUG(client.name() << " queue: stored scrobble, pending=" << (unsigned)cache_.size());

    return q.id;
}

void ScrobbleQueue::enterRateLimitCooldownLocked(std::time_t now, std::time_t cooldownSeconds)
{
    if (cooldownSeconds <= 0)
        cooldownSeconds = K_RATE_LIMIT_COOLDOWN_SECONDS;

    const std::time_t until = now + cooldownSeconds;
    if (until > rateLimitedUntil_)
        rateLimitedUntil_ = until;

    if (!rateLimitLogged_)
    {
        FS_INFO(client.name() << " queue: pausing retries for " << static_cast<long long>(cooldownSeconds) << "s.");
        rateLimitLogged_ = true;
    }
}

bool ScrobbleQueue::isRateLimitedLocked(std::time_t now)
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

void ScrobbleQueue::retryQueuedScrobbles(abort_callback& abort)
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

    if (dailyBudgetExhausted(store_, isShuttingDown))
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
    FS_DEBUG(client.name() << " queue: merge-save done, pending=" << (unsigned)cache_.size());
}

std::size_t ScrobbleQueue::getPendingScrobbleCount() const
{
    std::lock_guard<std::mutex> lock(mutex);
    ensureCacheLoadedLocked();
    return cache_.size();
}

std::vector<ScrobbleQueue::QueuedScrobble> ScrobbleQueue::getPendingScrobbles() const
{
    std::lock_guard<std::mutex> lock(mutex);
    ensureCacheLoadedLocked();
    return cache_;
}

bool ScrobbleQueue::hasDueScrobble(std::time_t now)
{
    if (dailyBudgetExhausted(store_, {}))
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

void ScrobbleQueue::clearAll()
{
    std::lock_guard<std::mutex> lock(mutex);
    cache_.clear();
    cacheLoaded_ = true;
    saveCacheLocked();
    rateLimitedUntil_ = 0;
    rateLimitLogged_ = false;
    FS_INFO(client.name() << " queue: cleared all pending scrobbles.");
}

bool ScrobbleQueue::drainEnabled()
{
    return cfgDrainEnabled.get() != 0;
}

std::chrono::seconds ScrobbleQueue::drainCooldown()
{
    int64_t cooldown = cfgDrainCooldownSeconds.get();

    if (cooldown < 0)
        cooldown = 0;
    else if (cooldown > K_RETRY_MAX_SECONDS)
        cooldown = K_RETRY_MAX_SECONDS;

    return std::chrono::seconds(cooldown);
}
