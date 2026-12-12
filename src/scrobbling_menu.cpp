//
//  scrobbling_menu.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "scrobbling_menu.h"
#include "lastfm_state.h"
#include "settings.h"
#include "lastfm_stats.h"
#include "scrobbling.h"

#include <foobar2000/SDK/foobar2000.h>

static const GUID GUID_SCROBBLING_MENU_GROUP = {
    0x7f4f3aa1, 0x1b7c, 0x4b6e, {0x9a, 0x23, 0x4e, 0x8d, 0x17, 0x39, 0x52, 0x11}};

static const GUID GUID_SCROBBLING_SUSPEND = {
    0x3b5aca2b, 0x731e, 0x4ac4, {0xa3, 0xc5, 0x59, 0x4f, 0xcd, 0x27, 0xea, 0x49}};
static const GUID GUID_LASTFM_STATS = {0xf101380d, 0xca3d, 0x464e, {0xbb, 0x1b, 0x3d, 0xbd, 0x0a, 0x04, 0x2b, 0xa3}};

namespace
{

static bool playbackMenuVisible()
{
    return foo_scrobbler::settings::showPlaybackMenu() && scrobblingAnyAuthenticated();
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
    case CMD_SUSPEND:
        return GUID_SCROBBLING_SUSPEND;
    case CMD_STATS:
        return GUID_LASTFM_STATS;
    default:
        uBugCheck();
    }
}

void ScrobblingMenu::get_name(t_uint32 index, pfc::string_base& out)
{
    switch (index)
    {
    case CMD_SUSPEND:
        out = scrobblingIsPaused() ? "Resume scrobbling" : "Pause scrobbling";
        break;
    case CMD_STATS:
        out = "Last.fm Statistics";
        break;
    default:
        uBugCheck();
    }
}

bool ScrobblingMenu::get_description(t_uint32 index, pfc::string_base& out)
{
    switch (index)
    {
    case CMD_SUSPEND:
        out = "Pause scrobbling to all services.";
        return true;
    case CMD_STATS:
        out = "Show Last.fm statistics.";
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
    if (!playbackMenuVisible())
        return false;

    get_name(index, text);
    if (index == CMD_STATS && !lastfmIsAuthenticated())
        flags = flag_disabled;
    return true;
}

void ScrobblingMenu::execute(t_uint32 index, ctx_t)
{
    switch (index)
    {
    case CMD_SUSPEND:
    {
        if (scrobblingIsPaused())
        {
            scrobblingResume();

            // The tracker notices the resume on its next playback tick and re-sends
            // Now Playing for the current track (NP-only path).

            // Do NOT retryAsync() here.
            // Queue will be retried on natural boundaries (next track -> onNowPlaying, stop -> retryAsync, etc).
        }
        else
        {
            scrobblingPause();
        }
        break;
    }
    case CMD_STATS:
        lastfmShowStatsWindow();
        break;

    default:
        uBugCheck();
    }
}

static mainmenu_commands_factory_t<ScrobblingMenu> scrobblingMenuFactory;
