//
//  lastfm_authenticator.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_authenticator.h"
#include "scrobble_pipeline.h"
#include "lastfm_state.h"
#include "settings.h"
#include "util.h"
#include "debug.h"

#include <foobar2000/SDK/foobar2000.h>
#include <foobar2000/SDK/threadPool.h>

static void onAuthenticated(ScrobblePipeline& scrobbler, const LastfmAuthState& state)
{
    const pfc::string8 owner = lastfmGetQueueOwnerUsername();

    if (owner.is_empty())
    {
        lastfmSetQueueOwnerUsername(state.username.c_str());
    }
    else if (std::string(owner.c_str()) != state.username)
    {
        scrobbler.clearQueue();
        lastfmSetQueueOwnerUsername(state.username.c_str());
    }

    scrobblingSetPaused(ScrobbleService::Lastfm, false);
    lastfmSetAuthState(state);

    scrobbler.onAuthenticationRecovered();
    scrobbler.retryAsync();
}

LastfmAuthenticator::LastfmAuthenticator(ILastfmAuthApi& api, ScrobblePipeline& scrobbler)
    : api(api), scrobbler(scrobbler)
{
}

bool LastfmAuthenticator::startAuth(std::string& outUrl)
{
    return api.startAuth(outUrl);
}

LastfmSessionResult LastfmAuthenticator::completeAuth(LastfmAuthState& outState)
{
    return api.completeAuth(outState);
}

void LastfmAuthenticator::logout()
{
    api.logout();
}

bool LastfmAuthenticator::hasPendingToken() const
{
    return api.hasPendingToken();
}

void LastfmAuthenticator::authenticateAsync()
{
    if (lastfmIsAuthenticated())
        return;

    if (busy.exchange(true))
    {
        FS_DEBUG("Last.fm authentication request already in progress.");
        return;
    }

    const bool pending = hasPendingToken();
    status.store(pending ? FlowStatus::Completing : FlowStatus::Starting);

    fb2k::inWorkerThread(
        [this, pending]
        {
            status.store(pending ? completeFlow() : startFlow());
            busy.store(false);
        });
}

void LastfmAuthenticator::clearAuthentication()
{
    scrobbler.resetInvalidSessionHandling();
    logout();
    lastfmSetAuthState({});
    status.store(FlowStatus::Cleared);
}

LastfmAuthenticator::FlowStatus LastfmAuthenticator::flowStatus() const
{
    return status.load();
}

bool LastfmAuthenticator::flowBusy() const
{
    return busy.load();
}

bool LastfmAuthenticator::openAuthorizationPage()
{
    if (!startAuth(authUrl) || authUrl.empty())
        return false;

    foo_scrobbler::util::openBrowserUrl(authUrl);
    return true;
}

LastfmAuthenticator::FlowStatus LastfmAuthenticator::startFlow()
{
    if (openAuthorizationPage())
        return FlowStatus::WaitingForBrowser;

    logout();
    return FlowStatus::StartFailed;
}

LastfmAuthenticator::FlowStatus LastfmAuthenticator::completeFlow()
{
    LastfmAuthState state;
    switch (completeAuth(state))
    {
    case LastfmSessionResult::SUCCESS:
        onAuthenticated(scrobbler, state);
        return FlowStatus::Idle;
    case LastfmSessionResult::NOT_AUTHORIZED:
        foo_scrobbler::util::openBrowserUrl(authUrl);
        return FlowStatus::NotGranted;
    case LastfmSessionResult::TOKEN_EXPIRED:
        logout();
        return openAuthorizationPage() ? FlowStatus::Expired : FlowStatus::Failed;
    case LastfmSessionResult::FAILED:
        break;
    }
    return FlowStatus::CompletionFailed;
}
