//
//  lastfm_auth.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <string>

#include "lastfm_auth_api.h"

// Starts the browser-based Last.fm auth flow.
// Fills outAuthUrl with the URL the user should be sent to.
bool lastfmBeginAuth(std::string& outAuthUrl);

// Completes auth given a callback URL (ignored in current flow).
// Fills authState with username + session key on success; caller persists it.
LastfmSessionResult lastfmCompleteAuthFromCallbackUrl(const std::string& callbackUrl, LastfmAuthState& authState);

// Clears stored credentials.
void lastfmLogout();

// Returns true if already requested a token and wait to complete auth.
bool lastfmHasPendingToken();
