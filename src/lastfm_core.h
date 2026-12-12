//
//  lastfm_core.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include "lastfm_client.h"
#include "scrobble_pipeline.h"
#include "lastfm_authenticator.h"

// Wiring-only singleton (module lifetime). No logic.
class LastfmCore
{
  public:
    static LastfmCore& instance();

    LastfmClient& client()
    {
        return m_client;
    }
    ScrobblePipeline& scrobbler()
    {
        return m_scrobbler;
    }
    LastfmAuthenticator& authenticator()
    {
        return m_authenticator;
    }

  private:
    LastfmCore();

  private:
    LastfmClient m_client;
    ScrobblePipeline m_scrobbler;
    LastfmAuthenticator m_authenticator;
};
