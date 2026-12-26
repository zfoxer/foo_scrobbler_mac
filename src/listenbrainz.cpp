//
//  listenbrainz.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "listenbrainz.h"
#include "listenbrainz_client.h"
#include "settings.h"
#include "util.h"
#include "scrobble_pipeline.h"
#include "debug.h"

#include <foobar2000/SDK/foobar2000.h>
#include <foobar2000/SDK/threadPool.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <memory>

static const GUID GUID_CFG_LISTENBRAINZ_TOKEN = {
    0x3d4f15d7, 0x4e80, 0x404d, {0x84, 0x6d, 0x93, 0x13, 0x3d, 0x1c, 0x72, 0xaa}};

static const GUID GUID_CFG_LISTENBRAINZ_USERNAME = {
    0xba53a95f, 0x3cb0, 0x4490, {0xb0, 0x1a, 0x55, 0x58, 0x23, 0xb6, 0x0d, 0x7c}};

static const GUID GUID_CFG_LISTENBRAINZ_QUEUE_OWNER = {
    0xcd5b400d, 0xf8d6, 0x488b, {0xa0, 0x7c, 0x02, 0xbe, 0xba, 0x60, 0xec, 0x8f}};

static const GUID GUID_CFG_LISTENBRAINZ_PENDING_SCROBBLES = {
    0x50ddcc20, 0xb8ed, 0x4430, {0x91, 0x5d, 0x0b, 0x32, 0xe6, 0x9c, 0x40, 0xde}};

static const GUID GUID_CFG_LISTENBRAINZ_DAILY_BUDGET = {
    0xebe4123f, 0x0aba, 0x4119, {0xb2, 0x5d, 0x97, 0x88, 0xf7, 0xf4, 0x4b, 0xe0}};

static const GUID GUID_CFG_LISTENBRAINZ_SCROBBLES_TODAY = {
    0xe7297567, 0x7231, 0x4e39, {0xaf, 0x1e, 0xb4, 0xb6, 0xe5, 0xc1, 0x65, 0xb9}};

static const GUID GUID_CFG_LISTENBRAINZ_DAY_STAMP = {
    0x579a419d, 0x38bc, 0x4d8f, {0xa5, 0x70, 0x1e, 0x64, 0xbc, 0xd4, 0x83, 0xa2}};

static cfg_string cfgListenBrainzToken(GUID_CFG_LISTENBRAINZ_TOKEN, "");
static cfg_string cfgListenBrainzUsername(GUID_CFG_LISTENBRAINZ_USERNAME, "");
static cfg_string cfgListenBrainzQueueOwner(GUID_CFG_LISTENBRAINZ_QUEUE_OWNER, "");
static cfg_string cfgListenBrainzPendingScrobbles(GUID_CFG_LISTENBRAINZ_PENDING_SCROBBLES, "");
static cfg_int cfgListenBrainzDailyBudget(GUID_CFG_LISTENBRAINZ_DAILY_BUDGET, 0);
static cfg_int cfgListenBrainzScrobblesToday(GUID_CFG_LISTENBRAINZ_SCROBBLES_TODAY, 0);
static cfg_int cfgListenBrainzDayStamp(GUID_CFG_LISTENBRAINZ_DAY_STAMP, 0);

static std::atomic<ListenBrainzFlow> flow{ListenBrainzFlow::Idle};
static ListenBrainzClient client;
static std::unique_ptr<ScrobblePipeline> pipeline;

bool listenbrainzIsAuthenticated()
{
    return !cfgListenBrainzToken.get().is_empty();
}

std::string listenbrainzToken()
{
    return cfgListenBrainzToken.get().c_str();
}

std::string listenbrainzUsername()
{
    return cfgListenBrainzUsername.get().c_str();
}

std::size_t listenbrainzPendingCount()
{
    ScrobblePipeline* scrobbler = listenbrainzScrobbler();
    return scrobbler ? scrobbler->pendingCount() : 0;
}

ListenBrainzFlow listenbrainzFlow()
{
    return flow.load();
}

ScrobblePipeline* listenbrainzScrobbler()
{
    if (!pipeline && client.hasAccount() && !core_api::is_shutting_down())
        pipeline = std::make_unique<ScrobblePipeline>(
            client, ScrobbleQueue::Store{cfgListenBrainzPendingScrobbles, cfgListenBrainzDailyBudget,
                                         cfgListenBrainzScrobblesToday, cfgListenBrainzDayStamp});
    return pipeline.get();
}

static void finishAuthentication(const std::string& token, const std::string& user)
{
    if (core_api::is_shutting_down())
        return;

    cfgListenBrainzToken.set(token.c_str());
    cfgListenBrainzUsername.set(user.c_str());
    flow.store(ListenBrainzFlow::Idle);
    FS_INFO("ListenBrainz authentication complete. User: " << user.c_str());
    scrobblingSetPaused(ScrobbleService::ListenBrainz, false);

    ScrobblePipeline* scrobbler = listenbrainzScrobbler();
    const pfc::string8 owner = cfgListenBrainzQueueOwner.get();
    if (!owner.is_empty() && user != owner.c_str())
        scrobbler->clearQueue();
    cfgListenBrainzQueueOwner.set(user.c_str());

    scrobbler->onAuthenticationRecovered();
    scrobbler->retryAsync();
}

void listenbrainzAuthenticate(std::string token)
{
    if (flow.load() == ListenBrainzFlow::Checking)
        return;

    token.erase(std::remove_if(token.begin(), token.end(), [](unsigned char c) { return std::isspace(c); }),
                token.end());
    if (token.empty())
    {
        flow.store(ListenBrainzFlow::AwaitingToken);
        fb2k::inWorkerThread([] { foo_scrobbler::util::openBrowserUrl("https://listenbrainz.org/settings/"); });
        return;
    }

    flow.store(ListenBrainzFlow::Checking);
    fb2k::inWorkerThread(
        [token]
        {
            std::string user;
            switch (listenbrainzValidateToken(token, user, fb2k::mainAborter()))
            {
            case ListenBrainzTokenCheck::Valid:
                fb2k::inMainThread([token, user] { finishAuthentication(token, user); });
                break;
            case ListenBrainzTokenCheck::Invalid:
                flow.store(ListenBrainzFlow::Rejected);
                break;
            case ListenBrainzTokenCheck::Failed:
                flow.store(ListenBrainzFlow::Failed);
                break;
            }
        });
}

void listenbrainzClearAuthentication(ListenBrainzFlow next)
{
    FS_DEBUG("ListenBrainz clearing cfg state.");

    const pfc::string8 user = cfgListenBrainzUsername.get();
    cfgListenBrainzToken.set("");
    if (next == ListenBrainzFlow::Cleared)
        cfgListenBrainzUsername.set("");
    flow.store(next);

    FS_INFO("ListenBrainz now authenticated=" << (listenbrainzIsAuthenticated() ? 1 : 0) << ", user='" << user << "'");
}

namespace
{
class ListenBrainzInitQuit : public initquit
{
  public:
    void on_quit() override
    {
        if (pipeline)
            pipeline->shutdown();
    }
};

initquit_factory_t<ListenBrainzInitQuit> listenbrainzInitQuitFactory;
} // namespace
