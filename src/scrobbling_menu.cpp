//
//  scrobbling_menu.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "scrobbling_menu.h"
#include "settings.h"
#include "lastfm_stats.h"
#include "listenbrainz_stats.h"
#include "scrobbling.h"

#include <foobar2000/SDK/foobar2000.h>

static const GUID GUID_SCROBBLING_MENU_GROUP = {
    0x7f4f3aa1, 0x1b7c, 0x4b6e, {0x9a, 0x23, 0x4e, 0x8d, 0x17, 0x39, 0x52, 0x11}};

static const GUID GUID_LASTFM_SUSPEND = {0x3b5aca2b, 0x731e, 0x4ac4, {0xa3, 0xc5, 0x59, 0x4f, 0xcd, 0x27, 0xea, 0x49}};
static const GUID GUID_LISTENBRAINZ_SUSPEND = {
    0x444dc27a, 0x3844, 0x4b94, {0xaf, 0xf5, 0x05, 0x3a, 0x43, 0x41, 0x8c, 0x53}};
static const GUID GUID_LASTFM_STATS = {0xf101380d, 0xca3d, 0x464e, {0xbb, 0x1b, 0x3d, 0xbd, 0x0a, 0x04, 0x2b, 0xa3}};
static const GUID GUID_LISTENBRAINZ_STATS = {
    0xcd1ab551, 0x4152, 0x42fb, {0xa6, 0x37, 0x09, 0xf9, 0x42, 0xb1, 0x11, 0x07}};

namespace
{

static bool playbackMenuVisible()
{
    return foo_scrobbler::settings::showPlaybackMenu() && scrobblingAnyAuthenticated();
}

static ScrobbleStats& statsFor(t_uint32 index)
{
    return index == ScrobblingMenu::CMD_LASTFM_SUSPEND || index == ScrobblingMenu::CMD_LASTFM_STATS
               ? lastfmStats()
               : listenbrainzStats();
}

static ScrobbleService serviceFor(t_uint32 index)
{
    return index == ScrobblingMenu::CMD_LASTFM_SUSPEND ? ScrobbleService::Lastfm : ScrobbleService::ListenBrainz;
}

class ScrobblingMenuGroup : public mainmenu_group_popup_v2
{
  public:
    GUID get_guid() override
    {
        return GUID_SCROBBLING_MENU_GROUP;
    }
    GUID get_parent() override
    {
        return mainmenu_groups::playback;
    }
    t_uint32 get_sort_priority() override
    {
        return mainmenu_commands::sort_priority_dontcare;
    }
    void get_display_string(pfc::string_base& out) override
    {
        out = "Scrobbling";
    }
    bool popup_condition() override
    {
        return playbackMenuVisible();
    }
};

FB2K_SERVICE_FACTORY(ScrobblingMenuGroup);
} // namespace

t_uint32 ScrobblingMenu::get_command_count()
{
    return CMD_COUNT;
}

GUID ScrobblingMenu::get_command(t_uint32 index)
{
    switch (index)
    {
    case CMD_LASTFM_SUSPEND:
        return GUID_LASTFM_SUSPEND;
    case CMD_LISTENBRAINZ_SUSPEND:
        return GUID_LISTENBRAINZ_SUSPEND;
    case CMD_LASTFM_STATS:
        return GUID_LASTFM_STATS;
    case CMD_LISTENBRAINZ_STATS:
        return GUID_LISTENBRAINZ_STATS;
    default:
        uBugCheck();
    }
}

void ScrobblingMenu::get_name(t_uint32 index, pfc::string_base& out)
{
    switch (index)
    {
    case CMD_LASTFM_SUSPEND:
    case CMD_LISTENBRAINZ_SUSPEND:
        out = ((scrobblingIsPaused(serviceFor(index)) ? "Resume " : "Pause ") + statsFor(index).name + " scrobbling")
                  .c_str();
        break;
    case CMD_LASTFM_STATS:
    case CMD_LISTENBRAINZ_STATS:
        out = (statsFor(index).name + " Statistics").c_str();
        break;
    default:
        uBugCheck();
    }
}

bool ScrobblingMenu::get_description(t_uint32 index, pfc::string_base& out)
{
    switch (index)
    {
    case CMD_LASTFM_SUSPEND:
    case CMD_LISTENBRAINZ_SUSPEND:
        out = ("Pause scrobbling to " + statsFor(index).name + ".").c_str();
        return true;
    case CMD_LASTFM_STATS:
    case CMD_LISTENBRAINZ_STATS:
        out = ("Show " + statsFor(index).name + " statistics.").c_str();
        return true;
    default:
        return false;
    }
}

GUID ScrobblingMenu::get_parent()
{
    return GUID_SCROBBLING_MENU_GROUP;
}

t_uint32 ScrobblingMenu::get_sort_priority()
{
    return sort_priority_dontcare;
}

bool ScrobblingMenu::get_display(t_uint32 index, pfc::string_base& text, uint32_t& flags)
{
    flags = 0;
    if (!playbackMenuVisible() || statsFor(index).user().empty())
        return false;

    get_name(index, text);
    return true;
}

void ScrobblingMenu::execute(t_uint32 index, ctx_t)
{
    if (statsFor(index).user().empty())
        return;

    switch (index)
    {
    case CMD_LASTFM_SUSPEND:
    case CMD_LISTENBRAINZ_SUSPEND:
    {
        if (scrobblingIsPaused(serviceFor(index)))
        {
            scrobblingSetPaused(serviceFor(index), false);

            // The tracker notices the resume on its next playback tick and re-sends
            // Now Playing for the current track (NP-only path).

            // Do NOT retryAsync() here.
            // Queue will be retried on natural boundaries (next track -> onNowPlaying, stop -> retryAsync, etc).
        }
        else
        {
            scrobblingSetPaused(serviceFor(index), true);
        }
        break;
    }
    case CMD_LASTFM_STATS:
    case CMD_LISTENBRAINZ_STATS:
        showStatsWindow(statsFor(index));
        break;

    default:
        uBugCheck();
    }
}

static mainmenu_commands_factory_t<ScrobblingMenu> scrobblingMenuFactory;
