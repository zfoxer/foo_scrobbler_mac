//
//  lastfm_auth.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_auth.h"
#include "lastfm_no.h"
#include "lastfm_state.h"
#include "util.h"
#include "debug.h"

#include <foobar2000/SDK/foobar2000.h>

#include <map>
#include <string>

namespace
{
static std::string lastfmPendingToken;
}

bool lastfmHasPendingToken()
{
    return !lastfmPendingToken.empty();
}

// Get token & browser URL
bool lastfmBeginAuth(std::string& outAuthUrl)
{
    outAuthUrl.clear();
    lastfmPendingToken.clear();

    const std::string apiKey = __key();
    const std::string apiSecret = __sec();

    if (apiKey.empty() || apiSecret.empty())
    {
        FS_INFO("Last.fm API key/secret not configured.");
        return false;
    }

    std::map<std::string, std::string> params = {
        {"api_key", apiKey},
        {"method", "auth.getToken"},
    };

    std::string sig;
    for (const auto& kv : params)
    {
        sig += kv.first;
        sig += kv.second;
    }
    sig += apiSecret;
    sig = foo_scrobbler::util::md5HexLower(sig);

    pfc::string8 url;
    url << "https://ws.audioscrobbler.com/2.0/?method=auth.getToken"
        << "&api_key=" << apiKey.c_str() << "&api_sig=" << sig.c_str() << "&format=json";

    pfc::string8 body;
    std::string httpError;
    if (!foo_scrobbler::util::httpGetToString(url, body, httpError))
    {
        FS_INFO("Last.fm auth.getToken request failed: " << (httpError.empty() ? "unknown error" : httpError.c_str()));
        return false;
    }

    std::string token;
    if (!foo_scrobbler::util::json::findString(body.c_str(), "token", token) || token.empty())
    {
        FS_INFO("Last.fm auth.getToken: token not found. (response omitted, size=" << body.get_length() << ")");
        return false;
    }

    lastfmPendingToken = token;

    outAuthUrl = "https://www.last.fm/api/auth/"
                 "?api_key=" +
                 apiKey + "&token=" + lastfmPendingToken;

    return true;
}

// Using the stored token, call auth.getSession
LastfmSessionResult lastfmCompleteAuthFromCallbackUrl(const std::string& callbackUrl, LastfmAuthState& authState)
{
    (void)callbackUrl;

    if (lastfmPendingToken.empty())
    {
        FS_DEBUG("Last.fm no pending token. Run lastfmBeginAuth() first.");
        return LastfmSessionResult::FAILED;
    }

    const std::string apiKey = __key();
    const std::string apiSecret = __sec();

    if (apiKey.empty() || apiSecret.empty())
    {
        FS_INFO("Last.fm API key/secret not configured.");
        return LastfmSessionResult::FAILED;
    }

    std::map<std::string, std::string> params = {
        {"api_key", apiKey},
        {"method", "auth.getSession"},
        {"token", lastfmPendingToken},
    };

    std::string sig;
    for (const auto& kv : params)
    {
        sig += kv.first;
        sig += kv.second;
    }
    sig += apiSecret;
    sig = foo_scrobbler::util::md5HexLower(sig);

    pfc::string8 url;
    url << "https://ws.audioscrobbler.com/2.0/?method=auth.getSession"
        << "&api_key=" << apiKey.c_str() << "&api_sig=" << sig.c_str() << "&token=" << lastfmPendingToken.c_str()
        << "&format=json";

    pfc::string8 body;
    std::string httpError;
    if (!foo_scrobbler::util::httpGetToString(url, body, httpError))
    {
        FS_INFO(
            "Last.fm auth.getSession request failed: " << (httpError.empty() ? "unknown error" : httpError.c_str()));
        return LastfmSessionResult::FAILED;
    }

    const foo_scrobbler::util::LastfmApiErrorInfo apiError = foo_scrobbler::util::extractLastfmApiError(body.c_str());
    if (apiError.hasError)
    {
        FS_INFO("Last.fm auth.getSession: API error " << apiError.errorCode << (apiError.message.empty() ? "" : ": ")
                                                      << apiError.message.c_str());
        switch (apiError.errorCode)
        {
        case 14:
            return LastfmSessionResult::NOT_AUTHORIZED;
        case 4:
        case 15:
            return LastfmSessionResult::TOKEN_EXPIRED;
        default:
            return LastfmSessionResult::FAILED;
        }
    }

    std::string name;
    std::string key;

    // Documented shape: {"session":{"name":...,"key":...,"subscriber":0}}
    if (!foo_scrobbler::util::json::findString(body.c_str(), "session.name", name) || name.empty())
    {
        FS_INFO("Last.fm auth.getSession: username not found. (response omitted, size=" << body.get_length() << ")");
        return LastfmSessionResult::FAILED;
    }
    if (!foo_scrobbler::util::json::findString(body.c_str(), "session.key", key) || key.empty())
    {
        FS_INFO("Last.fm auth.getSession: session key not found. (response omitted, size=" << body.get_length() << ")");
        return LastfmSessionResult::FAILED;
    }

    authState.username = name;
    authState.sessionKey = key;
    authState.isAuthenticated = true;

    FS_INFO("Last.fm authentication complete. User: " << authState.username.c_str());
    lastfmPendingToken.clear();
    return LastfmSessionResult::SUCCESS;
}

void lastfmLogout()
{
    FS_INFO("Last.fm clearing stored session.");
    LastfmAuthState state;
    state.isAuthenticated = false;
    state.username.clear();
    state.sessionKey.clear();
    lastfmSetAuthState(state);
}
