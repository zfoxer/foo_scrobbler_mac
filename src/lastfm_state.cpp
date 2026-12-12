//
//  lastfm_state.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_state.h"
#include "debug.h"

#include <foobar2000/SDK/foobar2000.h>

#include <mutex>

static const GUID GUID_CFG_LASTFM_AUTHENTICATED = {
    0xeccc9ee3, 0xedcb, 0x443b, {0x8c, 0xef, 0xaa, 0x1c, 0xc8, 0x28, 0x23, 0xeb}};

static const GUID GUID_CFG_LASTFM_USERNAME = {
    0x4cf9fab7, 0x1288, 0x4dc9, {0xb7, 0x81, 0x54, 0x5c, 0xda, 0xd3, 0xd7, 0x37}};

static const GUID GUID_CFG_LASTFM_SESSION_KEY = {
    0xdcf41b90, 0x9d00, 0x44f1, {0xa6, 0x1d, 0xf2, 0x99, 0x95, 0x27, 0x0e, 0x79}};

static const GUID GUID_CFG_LASTFM_QUEUE_OWNER_USERNAME = {
    0xf2b6fd80, 0xa0eb, 0x4272, {0x82, 0x65, 0x9f, 0xfb, 0xb2, 0x68, 0xda, 0xc0}};

static cfg_string cfgLastfmQueueOwner(GUID_CFG_LASTFM_QUEUE_OWNER_USERNAME, "");
static cfg_bool cfgLastfmAuthenticated(GUID_CFG_LASTFM_AUTHENTICATED, false);
static cfg_string cfgLastfmUsername(GUID_CFG_LASTFM_USERNAME, "");
static cfg_string cfgLastfmSessionKey(GUID_CFG_LASTFM_SESSION_KEY, "");

static std::mutex authMutex;

LastfmAuthState lastfmGetAuthState()
{
    std::lock_guard<std::mutex> lock(authMutex);
    LastfmAuthState state;
    state.isAuthenticated = cfgLastfmAuthenticated.get();
    state.username = cfgLastfmUsername.get();
    state.sessionKey = cfgLastfmSessionKey.get();
    return state;
}

void lastfmSetAuthState(const LastfmAuthState& state)
{
    std::lock_guard<std::mutex> lock(authMutex);
    cfgLastfmAuthenticated.set(state.isAuthenticated);
    cfgLastfmUsername.set(state.username.c_str());
    cfgLastfmSessionKey.set(state.sessionKey.c_str());
}

bool lastfmIsAuthenticated()
{
    std::lock_guard<std::mutex> lock(authMutex);
    return cfgLastfmAuthenticated.get();
}

void lastfmClearAuthentication()
{
    FS_DEBUG("Last.fm clearing cfg state.");

    pfc::string8 user;
    {
        std::lock_guard<std::mutex> lock(authMutex);
        user = cfgLastfmUsername.get();
        cfgLastfmAuthenticated.set(false);
        cfgLastfmUsername.set("");
        cfgLastfmSessionKey.set("");
    }

    pfc::string_formatter f;
    f << "Last.fm now authenticated=" << (lastfmIsAuthenticated() ? 1 : 0) << ", user='" << user << "'";
    FS_INFO(f.c_str());
}

pfc::string8 lastfmGetQueueOwnerUsername()
{
    std::lock_guard<std::mutex> lock(authMutex);
    return cfgLastfmQueueOwner.get();
}

void lastfmSetQueueOwnerUsername(const char* username)
{
    std::lock_guard<std::mutex> lock(authMutex);
    cfgLastfmQueueOwner.set(username ? username : "");
}

void lastfmClearQueueOwnerUsername()
{
    std::lock_guard<std::mutex> lock(authMutex);
    cfgLastfmQueueOwner.set("");
}
