//
//  lastfm_core.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "lastfm_core.h"

static const GUID GUID_CFG_LASTFM_PENDING_SCROBBLES = {
    0x9b3b2c41, 0x4c2d, 0x4d8f, {0x9a, 0xa1, 0x1e, 0x37, 0x5b, 0x6a, 0x82, 0x19}};

static const GUID GUID_CFG_LASTFM_DAILY_BUDGET = {
    0x98b413ba, 0xfd05, 0x47c2, {0xb6, 0x5a, 0x94, 0xe4, 0xc1, 0x69, 0x81, 0x13}};

static const GUID GUID_CFG_LASTFM_SCROBBLES_TODAY = {
    0x1f309229, 0x43df, 0x44f4, {0xaf, 0x42, 0x68, 0x63, 0xc6, 0xb4, 0x6f, 0x11}};

static const GUID GUID_CFG_LASTFM_DAY_STAMP = {
    0xb9d93960, 0x37ab, 0x4bd5, {0x89, 0xb1, 0x9d, 0xd3, 0x09, 0x73, 0xea, 0xbd}};

static cfg_string cfgLastfmPendingScrobbles(GUID_CFG_LASTFM_PENDING_SCROBBLES, "");

static cfg_int cfgLastfmDailyBudget(GUID_CFG_LASTFM_DAILY_BUDGET,
                                    900 // default to revise if needed
);

static cfg_int cfgLastfmScrobblesToday(GUID_CFG_LASTFM_SCROBBLES_TODAY, 0);

static cfg_int cfgLastfmDayStamp(GUID_CFG_LASTFM_DAY_STAMP, 0);

LastfmCore& LastfmCore::instance()
{
    static LastfmCore g;
    return g;
}

LastfmCore::LastfmCore()
    : m_client(), m_scrobbler(m_client, {cfgLastfmPendingScrobbles, cfgLastfmDailyBudget, cfgLastfmScrobblesToday,
                                         cfgLastfmDayStamp}),
      m_authenticator(m_client, m_scrobbler) // LastfmClient implements ILastfmAuthApi
{
}
