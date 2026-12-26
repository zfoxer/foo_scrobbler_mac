//
//  playback_tracker.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "exclusion_filters.h"
#include "playback_tracker.h"
#include "settings.h"
#include "util.h"
#include "scrobbling.h"
#include "debug.h"

#include <atomic>
#include <ctime>
#include <string>

namespace
{
static std::string evalTitleFormat(const metadb_handle_ptr& track, const service_ptr_t<titleformat_object>& script)
{
    if (!track.is_valid() || !script.is_valid())
        return {};

    pfc::string8 out;
    track->format_title(nullptr, out, script, nullptr);
    return foo_scrobbler::util::cleanTagValue(out.c_str());
}

static bool trackIsNetworkStream(const metadb_handle_ptr& track)
{
    if (!track.is_valid())
        return false;

    file_info_impl info;
    if (track->get_info(info) && info.get_length() > 0.0)
        for (const char* field : {"ARTIST", "ALBUM ARTIST", "COMPOSER", "PERFORMER"})
            if (!foo_scrobbler::util::cleanTagValue(info.meta_get(field, 0)).empty())
                return false;

    return foo_scrobbler::util::isNetworkStreamPath(track->get_path());
}

static void applyVariousArtistsRule(std::string& albumArtist)
{
    if (!foo_scrobbler::settings::treatVariousArtistsAsEmpty())
        return;

    if (albumArtist.empty())
        return;

    if (foo_scrobbler::util::isVariousArtistsValue(albumArtist))
        albumArtist.clear();
}

static bool isTrackInMediaLibrary(const metadb_handle_ptr& track)
{
    if (!track.is_valid())
        return false;

    static_api_ptr_t<library_manager> lm;
    return lm->is_item_in_library(track);
}

static int dynamicSourcesMode()
{
    const bool libraryOnly = foo_scrobbler::settings::onlyScrobbleFromMediaLibrary();
    const int configuredMode = foo_scrobbler::settings::configuredDynamicSourcesMode();

    if (libraryOnly && configuredMode != foo_scrobbler::settings::DynamicSourcesNone)
    {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true))
            FS_DEBUG("Dynamic sources: overridden to 'No dynamic sources' because Only-from-library is enabled.");
    }

    return libraryOnly ? foo_scrobbler::settings::DynamicSourcesNone : configuredMode;
}

} // namespace

void PlaybackTracker::recompileTfIfNeeded()
{
    static_api_ptr_t<titleformat_compiler> compiler;

    auto compileIfChanged =
        [&](const std::string& expr, std::string& cachedExpr, service_ptr_t<titleformat_object>& script)
    {
        if (expr == cachedExpr)
            return;

        cachedExpr = expr;
        script.release();
        if (!expr.empty())
            compiler->compile_safe(script, expr.c_str());
    };

    compileIfChanged(foo_scrobbler::settings::artistTitleFormat(), cachedArtistTfExpr_, artistTf_);
    compileIfChanged(foo_scrobbler::settings::albumArtistTitleFormat(), cachedAlbumArtistTfExpr_, albumArtistTf_);
    compileIfChanged(foo_scrobbler::settings::titleTitleFormat(), cachedTitleTfExpr_, titleTf_);
    compileIfChanged(foo_scrobbler::settings::albumTitleFormat(), cachedAlbumTfExpr_, albumTf_);
    compileIfChanged(foo_scrobbler::settings::mbidTitleFormat(), cachedMbidTfExpr_, mbidTf_);

    if (!fallbackArtistTf_.is_valid())
        compiler->compile_safe(fallbackArtistTf_, "[%Artist%]");

    if (!extraMbidsTf_.is_valid())
        compiler->compile_safe(extraMbidsTf_, "[$if2(%musicbrainz_albumid%,%musicbrainz album id%)|"
                                              "$if2(%musicbrainz_releasegroupid%,%musicbrainz release group id%)|"
                                              "$if2(%musicbrainz_releasetrackid%,%musicbrainz release track id%)|"
                                              "$if2(%musicbrainz_artistid%,%musicbrainz artist id%)|"
                                              "$if2(%musicbrainz_workid%,%musicbrainz work id%)]");
}

void PlaybackTracker::fillTrackInfoFromTf(const metadb_handle_ptr& track, TrackInfo& out)
{
    recompileTfIfNeeded();

    out.artist = evalTitleFormat(track, artistTf_);
    out.title = evalTitleFormat(track, titleTf_);
    out.album = evalTitleFormat(track, albumTf_);
    out.albumArtist = evalTitleFormat(track, albumArtistTf_);
    out.mbid = evalTitleFormat(track, mbidTf_);
    if (out.mbid.empty() && mbidTf_.is_valid() && track.is_valid())
        out.mbid = foo_scrobbler::util::mp3RecordingMbid(track->get_path());
    out.extraMbids = evalTitleFormat(track, extraMbidsTf_);

    applyVariousArtistsRule(out.albumArtist);

    if (foo_scrobbler::settings::treatVariousArtistsAsEmpty() &&
        foo_scrobbler::util::isVariousArtistsValue(out.artist) && out.albumArtist.empty())
    {
        std::string fallbackArtist = evalTitleFormat(track, fallbackArtistTf_);
        if (!fallbackArtist.empty())
            out.artist = fallbackArtist;
    }
}

unsigned PlaybackTracker::get_flags()
{
    return flag_on_playback_new_track | flag_on_playback_stop | flag_on_playback_time | flag_on_playback_seek |
           flag_on_playback_pause | flag_on_playback_edited | flag_on_playback_dynamic_info |
           flag_on_playback_dynamic_info_track;
}

void PlaybackTracker::resetState()
{
    isPlaying = false;
    playbackTime = 0.0;
    channel = PlaybackChannel::None;
    currentFooScrobblerTagAllows = true;
    fooScrobblerTagBlockLogged = false;
    nowPlayingEligible = false;
    playbackPaused = false;

    resetLocalChannelState();
    rules.reset(0.0);
    current = TrackInfo{};
    currentHandle.release();
    startWallclock = 0;

    resetDynamicChannelState();
}

void PlaybackTracker::resetLocalChannelState()
{
    local = LocalChannelState{};
}

void PlaybackTracker::resetDynamicChannelState()
{
    dynamic = DynamicChannelState{};
}

void PlaybackTracker::updateListeningClock(ListenClock& clock, double time, bool blocked)
{
    if (blocked)
    {
        // Avoid a big delta jump when resuming.
        clock.haveLastReportedTime = false;
        return;
    }

    if (!clock.haveLastReportedTime)
    {
        clock.lastReportedTime = time;
        clock.haveLastReportedTime = true;
        return;
    }

    const double delta = time - clock.lastReportedTime;
    if (delta > 0.0 && delta <= ScrobbleRulesConfig::DELTA)
        clock.effectiveSeconds += delta;

    clock.lastReportedTime = time;
}

bool PlaybackTracker::refreshFooScrobblerTagAllows()
{
    if (channel == PlaybackChannel::DynamicStream || !currentHandle.is_valid())
    {
        currentFooScrobblerTagAllows = true;
        return true;
    }

    file_info_impl info;
    if (!currentHandle->get_info(info))
    {
        currentFooScrobblerTagAllows = true;
        return true;
    }

    currentFooScrobblerTagAllows = foo_scrobbler::util::fooScrobblerTagAllowsSubmission(info);
    return currentFooScrobblerTagAllows;
}

bool PlaybackTracker::nowPlayingAllowed()
{
    return isPlaying && !playbackPaused && nowPlayingEligible && currentFooScrobblerTagAllows &&
           !current.artist.empty() && !current.title.empty() && scrobblingAnyAuthenticated() && !scrobblingIsPaused() &&
           !foo_scrobbler::settings::disableNowPlaying();
}

void PlaybackTracker::reconcileNowPlaying(NowPlayingSync sync)
{
    if (!nowPlayingAllowed())
        scrobblingRemoveNowPlaying();
    else if (sync == NowPlayingSync::TrackStart)
        scrobblingOnNowPlaying(current);
    else
        scrobblingSendNowPlayingOnly(current, sync == NowPlayingSync::Resend);
}

bool PlaybackTracker::trackIsExcluded(const TrackInfo& track, const file_info* externalInfo)
{
    return foo_scrobbler::exclusion_filters::isExcludedByTextOrRegexFilters(track.artist, track.title, track.album) ||
           foo_scrobbler::exclusion_filters::isExcludedByTitleFormattingFilter(currentHandle, track, externalInfo);
}

bool PlaybackTracker::currentTrackIsExcluded(const file_info* externalInfo)
{
    return trackIsExcluded(current, externalInfo);
}

void PlaybackTracker::refreshCurrentFileMetadata(bool allowDispatch)
{
    if (!isPlaying || channel != PlaybackChannel::LocalFile || !currentHandle.is_valid())
        return;

    file_info_impl info;
    if (!currentHandle->get_info(info))
        return;

    currentFooScrobblerTagAllows = foo_scrobbler::util::fooScrobblerTagAllowsSubmission(info);

    TrackInfo refreshed = current;
    fillTrackInfoFromTf(currentHandle, refreshed);

    const bool changed = refreshed.artist != current.artist || refreshed.title != current.title ||
                         refreshed.album != current.album || refreshed.albumArtist != current.albumArtist ||
                         refreshed.mbid != current.mbid || refreshed.extraMbids != current.extraMbids;

    current.artist = refreshed.artist;
    current.title = refreshed.title;
    current.album = refreshed.album;
    current.albumArtist = refreshed.albumArtist;
    current.mbid = refreshed.mbid;
    current.extraMbids = refreshed.extraMbids;

    const bool hasRequiredMetadata = !current.artist.empty() && !current.title.empty();
    if (local.state == LocalScrobbleState::WaitingForMetadata && hasRequiredMetadata)
        local.state = LocalScrobbleState::Tracking;

    if (!hasRequiredMetadata)
        return;

    nowPlayingEligible =
        (!foo_scrobbler::settings::onlyScrobbleFromMediaLibrary() || isTrackInMediaLibrary(currentHandle)) &&
        !currentTrackIsExcluded(&info);
    if (!nowPlayingEligible)
        return;

    if (local.state == LocalScrobbleState::BlockedByExclusionFilters)
        local.state = LocalScrobbleState::Tracking;

    if (local.state == LocalScrobbleState::Submitted)
        scrobblingRefreshPending(local.queuedId, current);

    if (!allowDispatch || scrobblingIsPaused() || !currentFooScrobblerTagAllows)
        return;

    reconcileNowPlaying(changed ? NowPlayingSync::Resend : NowPlayingSync::IfNeeded);
}

void PlaybackTracker::updateFromTrack(const metadb_handle_ptr& track)
{
    currentHandle = track;

    file_info_impl info;
    if (!track->get_info(info))
    {
        resetState();
        return;
    }

    currentFooScrobblerTagAllows =
        channel == PlaybackChannel::DynamicStream || foo_scrobbler::util::fooScrobblerTagAllowsSubmission(info);

    fillTrackInfoFromTf(track, current);

    current.durationSeconds = info.get_length();
    rules.reset(current.durationSeconds);
}

void PlaybackTracker::on_playback_new_track(metadb_handle_ptr track)
{
    const bool newIsStream = trackIsNetworkStream(track);
    FS_DEBUG("Track path: " << (track->get_path() ? track->get_path() : "<null>")
                            << " stream=" << (newIsStream ? "yes" : "no"));

    // Natural boundary: submit previous track (if eligible) before switching state.
    rules.paused = false;
    submitDynamicPendingIfAny();
    submitLocalScrobbleIfNeeded(false);
    scrobblingRetry();

    resetState();
    channel = newIsStream ? PlaybackChannel::DynamicStream : PlaybackChannel::LocalFile;
    isPlaying = true;
    playbackPaused = playback_control::get()->is_paused();
    startWallclock = std::time(nullptr);

    updateFromTrack(track);
    if (channel == PlaybackChannel::LocalFile)
        local.state = LocalScrobbleState::Tracking;

    if (current.artist.empty() || current.title.empty())
    {
        if (channel == PlaybackChannel::DynamicStream)
        {
            FS_DEBUG("Stream: missing artist/title at start, waiting for dynamic metadata.");
            dynamic.segmentState = DynamicSegmentState::WaitingForMetadata;
            return;
        }

        FS_INFO("Missing track info, not submitting.");
        return;
    }

    if (foo_scrobbler::settings::onlyScrobbleFromMediaLibrary() && !isTrackInMediaLibrary(track))
    {
        FS_DEBUG("Track deferred: not in Media Library.");
        return;
    }

    if (currentTrackIsExcluded())
    {
        FS_DEBUG("Track deferred: excluded by filters.");
        if (channel == PlaybackChannel::DynamicStream)
            dynamic.segmentState = DynamicSegmentState::WaitingForFilterRecovery;
        else
            local.state = LocalScrobbleState::WaitingForFilterRecovery;
        return;
    }

    nowPlayingEligible = true;

    if (scrobblingIsPaused() || !currentFooScrobblerTagAllows)
        return;

    FS_DEBUG("Now playing: " << current.artist.c_str() << " - " << current.title.c_str());

    reconcileNowPlaying(NowPlayingSync::TrackStart);
}

void PlaybackTracker::on_playback_time(double time)
{
    playbackTime = time;

    // currentFooScrobblerTagAllows is kept fresh at track start, on tag edits and right before submission.
    const bool suspended = scrobblingIsPaused();

    reconcileNowPlaying(NowPlayingSync::IfNeeded);

    const bool blocked = suspended || !currentFooScrobblerTagAllows;

    if (!suspended && !currentFooScrobblerTagAllows)
    {
        if (!fooScrobblerTagBlockLogged)
        {
            FS_DEBUG("Track ignored: FOO_SCROBBLER tag disabled.");
            fooScrobblerTagBlockLogged = true;
        }
    }
    else
    {
        fooScrobblerTagBlockLogged = false;
    }

    // Policy: while suspended or tag-disabled, freeze scrobble progress (do not count time).
    if (isPlaying && channel == PlaybackChannel::LocalFile && current.durationSeconds > 0.0)
        updateListeningClock(local.clock, time, blocked);
    else if (isPlaying && channel == PlaybackChannel::DynamicStream)
        updateListeningClock(dynamic.clock, time, blocked);

    if (channel == PlaybackChannel::DynamicStream)
    {
        // Stream-only: cache a dynamic scrobble payload once we have >=30s effective listening.
        maybeCacheDynamicScrobble(true);
        return;
    }

    // If we deferred an eligible scrobble while blocked, do not fire mid-track after unblock.
    // It will be handled on stop / new-track boundaries.
    if (local.state == LocalScrobbleState::DeferredUntilBoundary ||
        local.state == LocalScrobbleState::WaitingForMetadata || !scrobblingAnyAccount())
        return;

    submitLocalScrobbleIfNeeded(true);
}

void PlaybackTracker::on_playback_seek(double)
{
    // Re-baseline both clocks so seek distance is never counted as listened time.
    local.clock.haveLastReportedTime = false;
    dynamic.clock.haveLastReportedTime = false;
}

void PlaybackTracker::on_playback_pause(bool paused)
{
    rules.paused = paused;
    playbackPaused = paused;
    reconcileNowPlaying(NowPlayingSync::IfNeeded);
}

void PlaybackTracker::on_playback_stop(play_control::t_stop_reason reason)
{
    // A pause at the boundary must not veto an already-eligible scrobble.
    rules.paused = false;
    submitDynamicPendingIfAny();
    submitLocalScrobbleIfNeeded(false);
    if (reason != play_control::stop_reason_shutting_down && reason != play_control::stop_reason_starting_another)
        scrobblingRemoveNowPlaying();
    scrobblingRetry();
    resetState();
}

void PlaybackTracker::submitLocalScrobbleIfNeeded(bool allowFilterRecovery)
{
    if (channel != PlaybackChannel::LocalFile)
        return;

    if (!allowFilterRecovery && local.state == LocalScrobbleState::Submitted && currentTrackIsExcluded())
        scrobblingRefreshPending(local.queuedId, TrackInfo{});

    if (!isPlaying || local.state == LocalScrobbleState::Submitted || current.durationSeconds <= 0.0)
        return;

    if (allowFilterRecovery && local.state == LocalScrobbleState::BlockedByExclusionFilters)
        return;

    if (!rules.shouldScrobble())
        return;

    // Policy: Only submit from Media Library
    if (foo_scrobbler::settings::onlyScrobbleFromMediaLibrary() && currentHandle.is_valid())
    {
        if (!isTrackInMediaLibrary(currentHandle))
            return;
    }

    const double duration = current.durationSeconds;
    if (duration <= ScrobbleRulesConfig::MIN_TRACK_DURATION_SECONDS)
        return;

    const double threshold = rules.requiredPlaybackSeconds();

    if (local.clock.effectiveSeconds < threshold)
        return;

    refreshFooScrobblerTagAllows();

    // Last-moment refresh if mandatory tags look missing.
    if (currentHandle.is_valid())
    {
        file_info_impl info;
        if (currentHandle->get_info(info))
            fillTrackInfoFromTf(currentHandle, current);
    }

    // If still missing after refresh, block and wait for tag update.
    if (current.artist.empty() || current.title.empty())
    {
        if (local.state != LocalScrobbleState::WaitingForMetadata)
            FS_INFO("Scrobble blocked: Missing track info (artist/title). Will retry when tags update.");
        local.state = LocalScrobbleState::WaitingForMetadata;
        return;
    }

    if (local.state == LocalScrobbleState::WaitingForMetadata)
        local.state = LocalScrobbleState::Tracking;

    if (currentTrackIsExcluded())
    {
        if (local.state != LocalScrobbleState::BlockedByExclusionFilters)
            FS_DEBUG("Scrobble skipped: excluded by filters.");
        local.state = LocalScrobbleState::BlockedByExclusionFilters;
        nowPlayingEligible = false;
        return;
    }

    if (local.state == LocalScrobbleState::WaitingForFilterRecovery && !allowFilterRecovery)
        return;

    if (local.state == LocalScrobbleState::WaitingForFilterRecovery)
        local.state = LocalScrobbleState::Tracking;

    // Eligible, but suspended/tag-disabled -> remember and defer.
    if (scrobblingIsPaused() || !currentFooScrobblerTagAllows)
    {
        local.state = LocalScrobbleState::DeferredUntilBoundary;
        return;
    }

    if (!scrobblingAnyAccount())
        return;

    local.state = LocalScrobbleState::Submitted;

    local.queuedId = scrobblingQueue(current, playbackTime, startWallclock);
}

void PlaybackTracker::handleDynamicStreamUpdate(const file_info& info)
{
    if (!isPlaying || !currentHandle.is_valid())
        return;

    // Stream-only path. Library/local behavior never enters here.
    if (channel != PlaybackChannel::DynamicStream)
        return;

    const int mode = dynamicSourcesMode();
    if (mode == 0)
        return;

    std::string newArtist, newTitle, newAlbum;
    if (!foo_scrobbler::util::extractStreamArtistTitle(info, newArtist, newTitle, newAlbum))
        return;

    // Generic filter: station branding etc.
    if (foo_scrobbler::util::looksLikeStationTitle(newTitle))
    {
        FS_DEBUG("Stream dynamic ignored (looksLikeStationTitle): " << newTitle.c_str());
        return;
    }

    // De-dupe dynamic metadata updates (foobar may call both dynamic callbacks for the same change).
    // Keyed by stream URL + artist + title so the same track on another station still passes.
    const char* p = currentHandle->get_path();
    const std::string path = p ? p : "";

    if (path != dynamic.dedupLastPath)
    {
        dynamic.dedupLastPath = path;
        dynamic.dedupLastArtist.clear();
        dynamic.dedupLastTitle.clear();
    }

    if (newArtist == dynamic.dedupLastArtist && newTitle == dynamic.dedupLastTitle)
        return;

    dynamic.dedupLastArtist = newArtist;
    dynamic.dedupLastTitle = newTitle;

    // Apply the user's title-format scripts to stream metadata so streams honor the same formatting
    // (e.g. trimming "(...)" / "[...]") as local files. extractStreamArtistTitle() only reads raw tags.
    applyTitleFormatToStreamMetadata(info, newArtist, newTitle, newAlbum);

    if (newArtist == current.artist && newTitle == current.title && newAlbum == current.album)
        return;

    // Only do scrobble-related work in mode 2.
    if (mode == 2)
    {
        // We are about to switch to a new stream "track" (dynamic metadata change).
        // If the previous segment has already reached >=30s, it should be cached.
        maybeCacheDynamicScrobble(false);
        // Submit the previous segment (if cached) BEFORE switching to the new one.
        submitDynamicPendingIfAny();
    }

    const bool wasWaitingForMetadata = dynamic.segmentState == DynamicSegmentState::WaitingForMetadata;

    current.artist = newArtist;
    current.title = newTitle;
    current.album = newAlbum;

    // Start a new dynamic segment from this point.
    startDynamicSegment();
    dynamic.currentSegmentInfo.copy(info);
    dynamic.haveCurrentSegmentInfo = true;

    nowPlayingEligible = !currentTrackIsExcluded(&info);
    if (!nowPlayingEligible)
    {
        FS_DEBUG("Stream dynamic deferred: excluded by filters.");
        dynamic.segmentState = DynamicSegmentState::WaitingForFilterRecovery;
        return;
    }

    if (scrobblingIsPaused())
        return;

    // If we were waiting for dynamic metadata, this is the "start" of the stream track.
    if (wasWaitingForMetadata)
    {
        if (foo_scrobbler::settings::disableNowPlaying())
        {
            FS_DEBUG("Dynamic NP suppressed (stream start): " << current.artist.c_str() << " - "
                                                              << current.title.c_str());
        }
        else
        {
            FS_DEBUG("Submitting dynamic NP (stream start): " << current.artist.c_str() << " - "
                                                              << current.title.c_str());
            reconcileNowPlaying(NowPlayingSync::TrackStart);
        }
        return;
    }

    // Otherwise it's an update / track change.
    if (foo_scrobbler::settings::disableNowPlaying())
    {
        FS_DEBUG("NP suppressed (dynamic): " << current.artist.c_str() << " - " << current.title.c_str());
    }
    else
    {
        FS_DEBUG("Submitting dynamic NP: " << current.artist.c_str() << " - " << current.title.c_str());
        reconcileNowPlaying(NowPlayingSync::Resend);
    }
}

void PlaybackTracker::applyTitleFormatToStreamMetadata(const file_info& info, std::string& artist, std::string& title,
                                                       std::string& album)
{
    if (!currentHandle.is_valid())
        return;

    recompileTfIfNeeded();

    // Write the parsed values into a temporary info so scripts referencing %artist%/%title%/%album%
    // see what we actually scrobble, not the raw combined stream tag (e.g. "Artist - Title").
    file_info_impl tfInfo;
    tfInfo.copy(info);
    tfInfo.meta_set("ARTIST", artist.c_str());
    tfInfo.meta_set("TITLE", title.c_str());
    tfInfo.meta_set("ALBUM", album.c_str());

    auto evalExternal = [&](const service_ptr_t<titleformat_object>& script) -> std::string
    {
        if (!script.is_valid())
            return {};

        pfc::string8 out;
        currentHandle->format_title_from_external_info(tfInfo, nullptr, out, script, nullptr);
        return foo_scrobbler::util::cleanTagValue(out.c_str());
    };

    const std::string formattedArtist = evalExternal(artistTf_);
    if (!formattedArtist.empty())
        artist = formattedArtist;

    const std::string formattedTitle = evalExternal(titleTf_);
    if (!formattedTitle.empty())
        title = formattedTitle;

    const std::string formattedAlbum = evalExternal(albumTf_);
    if (!formattedAlbum.empty())
        album = formattedAlbum;
}

void PlaybackTracker::startDynamicSegment()
{
    dynamic.segmentState = DynamicSegmentState::Tracking;
    dynamic.segmentStartWallclock = std::time(nullptr);
    dynamic.clock = ListenClock{};
}

void PlaybackTracker::maybeCacheDynamicScrobble(bool allowFilterRecovery)
{
    // Only cache when dynamic scrobbling is enabled (mode 2).
    if (dynamicSourcesMode() != foo_scrobbler::settings::DynamicSourcesNowPlayingAndScrobbling)
        return;

    if (!currentHandle.is_valid() || channel != PlaybackChannel::DynamicStream)
        return;

    if (dynamic.segmentState != DynamicSegmentState::Tracking &&
        dynamic.segmentState != DynamicSegmentState::WaitingForFilterRecovery)
        return;

    if (dynamic.pendingState == DynamicPendingState::Cached || current.artist.empty() || current.title.empty())
        return;

    // Cache exactly once when effective listening reaches 30s.
    if (dynamic.clock.effectiveSeconds < 30.0)
        return;

    const file_info* currentSegmentInfo = dynamic.haveCurrentSegmentInfo ? &dynamic.currentSegmentInfo : nullptr;
    if (currentTrackIsExcluded(currentSegmentInfo))
    {
        if (dynamic.segmentState != DynamicSegmentState::WaitingForFilterRecovery)
            FS_DEBUG("Stream scrobble skipped: excluded by filters.");
        dynamic.segmentState = DynamicSegmentState::WaitingForFilterRecovery;
        return;
    }

    if (dynamic.segmentState == DynamicSegmentState::WaitingForFilterRecovery && !allowFilterRecovery)
        return;

    dynamic.segmentState = DynamicSegmentState::Tracking;

    dynamic.pendingState = DynamicPendingState::Cached;
    dynamic.pendingTrack = current;
    dynamic.havePendingSegmentInfo = dynamic.haveCurrentSegmentInfo;
    if (dynamic.havePendingSegmentInfo)
        dynamic.pendingSegmentInfo.copy(dynamic.currentSegmentInfo);
    dynamic.pendingPlaybackTime = playbackTime;
    dynamic.pendingStartWallclock = dynamic.segmentStartWallclock;

    FS_DEBUG("Stream scrobble cached: " << current.artist.c_str() << " - " << current.title.c_str());
}

void PlaybackTracker::submitDynamicPendingIfAny()
{
    if (dynamic.pendingState != DynamicPendingState::Cached)
        return;

    if (!currentHandle.is_valid() || channel != PlaybackChannel::DynamicStream)
        return;

    if (dynamicSourcesMode() != foo_scrobbler::settings::DynamicSourcesNowPlayingAndScrobbling)
        return;

    // Keep global policy consistent. If user selected "only from Media Library", streams never scrobble.
    if (foo_scrobbler::settings::onlyScrobbleFromMediaLibrary())
        return;

    // Do not submit while suspended; keep it cached for the next boundary after resume.
    if (scrobblingIsPaused())
        return;

    if (!scrobblingAnyAccount())
        return;

    const file_info* pendingSegmentInfo = dynamic.havePendingSegmentInfo ? &dynamic.pendingSegmentInfo : nullptr;
    if (trackIsExcluded(dynamic.pendingTrack, pendingSegmentInfo))
    {
        dynamic.pendingState = DynamicPendingState::Empty;
        dynamic.pendingTrack = TrackInfo{};
        dynamic.havePendingSegmentInfo = false;
        return;
    }

    dynamic.pendingState = DynamicPendingState::Empty;

    scrobblingQueue(dynamic.pendingTrack, dynamic.pendingPlaybackTime, dynamic.pendingStartWallclock);
    dynamic.pendingTrack = TrackInfo{};
    dynamic.havePendingSegmentInfo = false;
    scrobblingRetry();
}

void PlaybackTracker::on_playback_dynamic_info(const file_info& info)
{
    handleDynamicStreamUpdate(info);
}

void PlaybackTracker::on_playback_dynamic_info_track(const file_info& info)
{
    handleDynamicStreamUpdate(info);
}

// Remaining callbacks
void PlaybackTracker::on_playback_starting(play_control::t_track_command, bool)
{
}
void PlaybackTracker::on_playback_edited(metadb_handle_ptr track)
{
    currentHandle = track;
    refreshFooScrobblerTagAllows();
    refreshCurrentFileMetadata(true);
    if (local.state == LocalScrobbleState::Submitted && (!nowPlayingEligible || !currentFooScrobblerTagAllows))
    {
        scrobblingRefreshPending(local.queuedId, TrackInfo{});
        local.state = LocalScrobbleState::DeferredUntilBoundary;
    }
    reconcileNowPlaying(NowPlayingSync::IfNeeded);
}
void PlaybackTracker::on_volume_change(float)
{
}

void PlaybackTracker::queuePendingAtShutdown()
{
    rules.paused = false;
    maybeCacheDynamicScrobble(false);
    submitDynamicPendingIfAny();
    submitLocalScrobbleIfNeeded(false);
}

static play_callback_static_factory_t<PlaybackTracker> playbackTrackerFactory;

class PlaybackTrackerShutdownHook : public initquit
{
  public:
    void on_quit() override
    {
        playbackTrackerFactory.get_static_instance().queuePendingAtShutdown();
    }
};

static initquit_factory_t<PlaybackTrackerShutdownHook> playbackTrackerShutdownHookFactory;
