//
//  settings.h
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#pragma once

#include <string>

namespace foo_scrobbler::settings
{

enum ConsoleLevel
{
    ConsoleNone = 0,
    ConsoleBasic = 1,
    ConsoleDebug = 2
};

enum DynamicSourcesMode
{
    DynamicSourcesNone = 0,
    DynamicSourcesNowPlayingOnly = 1,
    DynamicSourcesNowPlayingAndScrobbling = 2
};

int consoleLevel();
void setConsoleLevel(int value);

bool showPlaybackMenu();
void setShowPlaybackMenu(bool enabled);

bool disableNowPlaying();
void setDisableNowPlaying(bool enabled);

bool onlyScrobbleFromMediaLibrary();
void setOnlyScrobbleFromMediaLibrary(bool enabled);

int configuredDynamicSourcesMode();
int effectiveDynamicSourcesMode();
void setDynamicSourcesMode(int value);

#define DECLARE_STRING_SETTING(getter, setter)                                                                         \
    std::string getter();                                                                                              \
    void setter(const std::string& value);

DECLARE_STRING_SETTING(artistTitleFormat, setArtistTitleFormat)
DECLARE_STRING_SETTING(albumArtistTitleFormat, setAlbumArtistTitleFormat)
DECLARE_STRING_SETTING(titleTitleFormat, setTitleTitleFormat)
DECLARE_STRING_SETTING(albumTitleFormat, setAlbumTitleFormat)
DECLARE_STRING_SETTING(mbidTitleFormat, setMbidTitleFormat)

bool treatVariousArtistsAsEmpty();
void setTreatVariousArtistsAsEmpty(bool enabled);

DECLARE_STRING_SETTING(excludedArtistsPatternList, setExcludedArtistsPatternList)
DECLARE_STRING_SETTING(excludedTitlesPatternList, setExcludedTitlesPatternList)
DECLARE_STRING_SETTING(excludedAlbumsPatternList, setExcludedAlbumsPatternList)
DECLARE_STRING_SETTING(excludedTitleFormatExpression, setExcludedTitleFormatExpression)
DECLARE_STRING_SETTING(excludedGenreTemplateValueList, setExcludedGenreTemplateValueList)
DECLARE_STRING_SETTING(excludedMediaKindTemplateValueList, setExcludedMediaKindTemplateValueList)
DECLARE_STRING_SETTING(excludedPathTemplateValueList, setExcludedPathTemplateValueList)
DECLARE_STRING_SETTING(excludedCommentTemplateValueList, setExcludedCommentTemplateValueList)

#undef DECLARE_STRING_SETTING

} // namespace foo_scrobbler::settings

enum class ScrobbleService
{
    Lastfm = 1,
    ListenBrainz = 2
};

bool scrobblingIsPaused(ScrobbleService service);
void scrobblingSetPaused(ScrobbleService service, bool paused);
