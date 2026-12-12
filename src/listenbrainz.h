//
//  listenbrainz.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <cstddef>
#include <string>

class ScrobblePipeline;

enum class ListenBrainzFlow
{
    Idle,
    AwaitingToken,
    Checking,
    Rejected,
    Failed,
    Cleared
};

bool listenbrainzIsAuthenticated();
std::string listenbrainzToken();
std::string listenbrainzUsername();
std::size_t listenbrainzPendingCount();
ListenBrainzFlow listenbrainzFlow();
ScrobblePipeline* listenbrainzScrobbler();
void listenbrainzAuthenticate(std::string token);
void listenbrainzClearAuthentication(ListenBrainzFlow next = ListenBrainzFlow::Cleared);
