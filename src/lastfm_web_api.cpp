//
//  lastfm_web_api.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos.
//

#include "lastfm_web_api.h"
#include "lastfm_no.h"
#include "lastfm_state.h"
#include "util.h"
#include "debug.h"

#include <foobar2000/SDK/foobar2000.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <cassert>

namespace
{
using ApiParams = std::map<std::string, std::string>;
using JsonValue = foo_scrobbler::util::json::Value;

static std::atomic<bool> apiKeyRejected{false};

struct ApiOutcome
{
    ScrobbleResult result = ScrobbleResult::OTHER_ERROR;
    int apiError = 0;
    std::string apiMessage;
    bool hasJson = false;
    int ignoredCount = 0;
};

struct ScrobbleAuth
{
    LastfmAuthState state;
    std::string apiKey;
    std::string apiSecret;
};

static const char* scrobbleResultToString(ScrobbleResult result)
{
    switch (result)
    {
    case ScrobbleResult::SUCCESS:
        return "SUCCESS";
    case ScrobbleResult::TEMPORARY_ERROR:
        return "TEMPORARY_ERROR";
    case ScrobbleResult::RATE_LIMITED:
        return "RATE_LIMITED";
    case ScrobbleResult::INVALID_SESSION:
        return "INVALID_SESSION";
    case ScrobbleResult::OTHER_ERROR:
        return "OTHER_ERROR";
    }

    return "UNKNOWN";
}

static ApiOutcome classifyResponse(bool httpOk, const std::string& httpError, const pfc::string8& body,
                                   bool scrobble = false)
{
    ApiOutcome out;

    // Transport failure
    if (!httpOk)
    {
        FS_INFO("Last.fm HTTP failure: " << (httpError.empty() ? "unknown error" : httpError.c_str()));
        out.result = ScrobbleResult::TEMPORARY_ERROR;
        return out;
    }

    const char* bodyC = body.c_str();

    foo_scrobbler::util::LastfmApiErrorInfo apiInfo = foo_scrobbler::util::extractLastfmApiError(bodyC);

    if (!apiInfo.hasJson || (scrobble && !apiInfo.hasError && !apiInfo.hasScrobbleCounts))
    {
        FS_INFO("Last.fm response is not valid (size=" << body.get_length() << ")");
        out.result = ScrobbleResult::TEMPORARY_ERROR;
        return out;
    }

    out.hasJson = true;

    if (apiInfo.hasError)
    {
        out.apiError = apiInfo.errorCode;
        out.apiMessage = apiInfo.message;

        switch (apiInfo.errorCode)
        {
        case 9:
            out.result = ScrobbleResult::INVALID_SESSION;
            break;

        case 10:
        case 26:
            apiKeyRejected = true;
            [[fallthrough]];
        case 8:
        case 11:
        case 16:
        case 33:
            out.result = ScrobbleResult::TEMPORARY_ERROR;
            break;
        case 29:
            out.result = ScrobbleResult::RATE_LIMITED;
            break;
        default:
            out.result = ScrobbleResult::OTHER_ERROR;
            break;
        }

        FS_INFO("Last.fm API error " << apiInfo.errorCode << (apiInfo.message.empty() ? "" : ": ")
                                     << apiInfo.message.c_str());
        return out;
    }

    out.ignoredCount = apiInfo.ignoredCount;

    if (apiInfo.hasScrobbleCounts && apiInfo.ignoredCount > 0)
    {
        FS_INFO("Last.fm ignored " << apiInfo.ignoredCount << " of " << (apiInfo.acceptedCount + apiInfo.ignoredCount)
                                   << " scrobbles, still reported as success.");
    }

    // Success
    apiKeyRejected = false;
    out.result = ScrobbleResult::SUCCESS;
    return out;
}

static bool extractTrackOutcomes(const char* body, std::vector<TrackOutcome>& out)
{
    out.clear();

    JsonValue root;
    if (!foo_scrobbler::util::json::parse(body, root))
        return false;

    const JsonValue* node = root.at("scrobbles.scrobble");
    if (!node)
        return false;

    const bool single = node->isObject();
    if (!single && node->type != JsonValue::Type::Array)
        return false;

    const std::size_t count = single ? 1 : node->items.size();
    for (std::size_t i = 0; i < count; ++i)
    {
        const JsonValue& entry = single ? *node : node->items[i];
        if (!entry.isObject())
            return false;

        TrackOutcome outcome;
        const JsonValue* code = entry.at("ignoredMessage.code");

        int value = 0;
        if (code && code->asInt(value) && value != 0)
        {
            outcome.accepted = false;
            outcome.ignoredCode = value;

            if (const JsonValue* text = entry.at("ignoredMessage.#text"))
                text->asString(outcome.ignoredText);
        }

        out.push_back(std::move(outcome));
    }

    return true;
}

#ifdef FS_DEBUG

static void selfTest_extractLastfmApiError()
{
    {
        auto info = foo_scrobbler::util::extractLastfmApiError(nullptr);
        assert(!info.hasJson);
    }

    {
        auto info = foo_scrobbler::util::extractLastfmApiError("not json at all");
        assert(!info.hasJson);
    }

    {
        auto info = foo_scrobbler::util::extractLastfmApiError("{\"foo\":1}");
        assert(info.hasJson);
        assert(!info.hasError);
    }

    {
        auto info = foo_scrobbler::util::extractLastfmApiError("{\"error\":9,\"message\":\"Invalid session key\"}");
        assert(info.hasJson);
        assert(info.hasError);
        assert(info.errorCode == 9);
        assert(!info.message.empty());
    }

    {
        // A nested "error" is not a top-level API error.
        auto info = foo_scrobbler::util::extractLastfmApiError(
            "{\"scrobbles\":{\"scrobble\":{\"ignoredMessage\":{\"code\":\"1\"},\"error\":7}}}");
        assert(info.hasJson);
        assert(!info.hasError);
        assert(!info.hasScrobbleCounts);
    }

    {
        // Refused tracks are reported next to the accepted ones, not as an API error.
        auto info = foo_scrobbler::util::extractLastfmApiError(
            "{\"scrobbles\":{\"@attr\":{\"accepted\":3,\"ignored\":\"2\"},\"scrobble\":[]}}");
        assert(info.hasJson);
        assert(!info.hasError);
        assert(info.hasScrobbleCounts);
        assert(info.acceptedCount == 3);
        assert(info.ignoredCount == 2);
    }

    {
        // JSON glued to something else is not JSON, and neither is a truncated body.
        assert(!foo_scrobbler::util::extractLastfmApiError("{\"error\":9} <html>oops</html>").hasJson);
        assert(!foo_scrobbler::util::extractLastfmApiError("{\"error\":9").hasJson);
    }

    {
        // \uXXXX is decoded to UTF-8, surrogate pairs included.
        auto info =
            foo_scrobbler::util::extractLastfmApiError("{\"error\":6,\"message\":\"Bj\\u00f6rk \\ud83c\\udfb5\"}");
        assert(info.message == "Bj\xc3\xb6rk \xf0\x9f\x8e\xb5");

        // An unpaired surrogate must leave valid UTF-8: these strings reach NSString.
        auto lone = foo_scrobbler::util::extractLastfmApiError("{\"error\":6,\"message\":\"\\ud83cX\"}");
        assert(lone.message == "\xef\xbf\xbdX");
    }

    {
        std::string value;
        const char* session = "{\"session\":{\"name\":\"user\",\"key\":\"sk\"}}";
        assert(foo_scrobbler::util::json::findString(session, "session.key", value) && value == "sk");
        assert(!foo_scrobbler::util::json::findString(session, "key", value));
    }
}

#endif

static std::string buildApiSignature(const ApiParams& params, const std::string& apiSecret)
{
    std::string sigSrc;
    for (const auto& kv : params)
    {
        sigSrc += kv.first;
        sigSrc += kv.second;
    }
    sigSrc += apiSecret;

    return foo_scrobbler::util::md5HexLower(sigSrc);
}

static std::string buildSignedFormBody(const ApiParams& params, const std::string& apiSecret)
{
    const std::string apiSig = buildApiSignature(params, apiSecret);

    std::string body;
    bool first = true;
    auto append = [&](const std::string& key, const std::string& value)
    {
        if (!first)
            body += "&";
        first = false;

        body += foo_scrobbler::util::urlEncode(key);
        body += "=";
        body += foo_scrobbler::util::urlEncode(value);
    };

    for (const auto& kv : params)
        append(kv.first, kv.second);

    append("api_sig", apiSig);
    append("format", "json");
    return body;
}

static std::time_t resolveStartTimestamp(const ScrobbleRequest& request, std::time_t now)
{
    if (request.startTimestamp > 0)
        return request.startTimestamp;

    if (now <= 0)
        now = 0;

    return now - static_cast<std::time_t>(request.playbackSeconds);
}

static void appendOptionalTrackParams(ApiParams& params, const TrackInfo& track, const std::string& suffix,
                                      bool roundDuration)
{
    if (!track.album.empty())
        params["album" + suffix] = track.album;
    if (!track.albumArtist.empty())
        params["albumArtist" + suffix] = track.albumArtist;
    if (!track.mbid.empty())
        params["mbid" + suffix] = track.mbid;
    if (track.durationSeconds > 0.0)
    {
        const int duration =
            roundDuration ? static_cast<int>(track.durationSeconds + 0.5) : static_cast<int>(track.durationSeconds);
        params["duration" + suffix] = std::to_string(duration);
    }
}

static bool appendIndexedScrobbleParams(ApiParams& params, const ScrobbleRequest& request, std::size_t index,
                                        std::time_t now)
{
    const TrackInfo& track = request.track;
    if (track.artist.empty() || track.title.empty())
        return false;

    const std::string suffix = "[" + std::to_string(index) + "]";
    params["artist" + suffix] = track.artist;
    params["track" + suffix] = track.title;
    params["timestamp" + suffix] = std::to_string(static_cast<long long>(resolveStartTimestamp(request, now)));

    appendOptionalTrackParams(params, track, suffix, false);
    return true;
}

static bool buildNowPlayingParams(std::map<std::string, std::string>& params, std::string& apiSecretOut,
                                  const TrackInfo& track)
{
    LastfmAuthState state = lastfmGetAuthState();
    if (!state.isAuthenticated || state.sessionKey.empty())
    {
        FS_INFO("Last.fm NowPlaying: not authenticated, skipping.");
        return false;
    }

    if (track.artist.empty() || track.title.empty())
    {
        FS_INFO("Last.fm NowPlaying: missing track info, not submitting.");
        return false;
    }

    const std::string apiKey = __key();
    const std::string apiSecret = __sec();

    if (apiKey.empty() || apiSecret.empty())
    {
        FS_INFO("Last.fm NowPlaying: API key/secret not configured.");
        return false;
    }

    apiSecretOut = apiSecret;

    params = {
        {"api_key", apiKey},      {"artist", track.artist},
        {"track", track.title},   {"method", "track.updateNowPlaying"},
        {"sk", state.sessionKey},
    };

    appendOptionalTrackParams(params, track, "", true);
    return true;
}

static ScrobbleResult loadScrobbleAuth(ScrobbleAuth& out, const char* logPrefix)
{
    out.state = lastfmGetAuthState();
    if (!out.state.isAuthenticated || out.state.sessionKey.empty())
    {
        FS_INFO(logPrefix << ": no valid auth state.");
        return ScrobbleResult::INVALID_SESSION;
    }

    out.apiKey = __key();
    out.apiSecret = __sec();

    if (out.apiKey.empty() || out.apiSecret.empty())
    {
        FS_INFO(logPrefix << ": API key/secret not configured.");
        return ScrobbleResult::OTHER_ERROR;
    }

    return ScrobbleResult::SUCCESS;
}

static ScrobbleResult postNowPlayingAndClassify(const std::string& formBody, abort_callback& abort,
                                                const char* okMessage = "Last.fm NowPlaying OK.")
{
    pfc::string8 body;
    std::string httpError;

    const bool httpOk = foo_scrobbler::util::httpPostFormToString("https://ws.audioscrobbler.com/2.0/", formBody, body,
                                                                  httpError, abort);

    if (httpOk)
        FS_DEBUG("Last.fm NowPlaying response received. (size=" << body.get_length() << ")");

    const ApiOutcome outcome = classifyResponse(httpOk, httpError, body);

    if (outcome.result == ScrobbleResult::SUCCESS)
    {
        FS_DEBUG(okMessage);
        return ScrobbleResult::SUCCESS;
    }

    return outcome.result;
}
} // namespace

bool lastfmApiKeyRejected()
{
    return apiKeyRejected;
}

ScrobbleResult LastfmWebApi::updateNowPlaying(const TrackInfo& track, abort_callback& abort)
{
    std::map<std::string, std::string> params;
    std::string apiSecret;

    if (!buildNowPlayingParams(params, apiSecret, track))
    {
        return ScrobbleResult::OTHER_ERROR;
    }

    const std::string formBody = buildSignedFormBody(params, apiSecret);
    return postNowPlayingAndClassify(formBody, abort);
}

ScrobbleResult LastfmWebApi::removeNowPlaying(abort_callback& abort)
{
    ScrobbleAuth auth;
    const ScrobbleResult authResult = loadScrobbleAuth(auth, "Last.fm RemoveNowPlaying");
    if (authResult != ScrobbleResult::SUCCESS)
        return authResult;

    std::map<std::string, std::string> params = {
        {"api_key", auth.apiKey},
        {"method", "track.removeNowPlaying"},
        {"sk", auth.state.sessionKey},
    };

    return postNowPlayingAndClassify(buildSignedFormBody(params, auth.apiSecret), abort, "Last.fm NowPlaying removed.");
}

ScrobbleResult LastfmWebApi::scrobble(const TrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                                      abort_callback& abort, TrackOutcome* outOutcome)
{
    if (outOutcome)
        *outOutcome = TrackOutcome();

#ifdef FS_DEBUG
    static bool tested = (selfTest_extractLastfmApiError(), true);
    (void)tested;
#endif

    ScrobbleAuth auth;
    const ScrobbleResult authResult = loadScrobbleAuth(auth, "Last.fm scrobble");
    if (authResult != ScrobbleResult::SUCCESS)
        return authResult;

    std::time_t startTs = 0;
    if (startTimestamp > 0)
    {
        startTs = startTimestamp;
    }
    else
    {
        std::time_t now = std::time(nullptr);
        if (now <= 0)
            now = 0;
        startTs = now - static_cast<std::time_t>(playbackSeconds);
    }

    ApiParams params = {
        {"api_key", auth.apiKey},     {"artist", track.artist},
        {"track", track.title},       {"timestamp", std::to_string(static_cast<long long>(startTs))},
        {"method", "track.scrobble"}, {"sk", auth.state.sessionKey},
    };

    appendOptionalTrackParams(params, track, "", false);

    pfc::string8 body;
    std::string httpError;

    const std::string formBody = buildSignedFormBody(params, auth.apiSecret);
    const bool httpOk = foo_scrobbler::util::httpPostFormToString("https://ws.audioscrobbler.com/2.0/", formBody, body,
                                                                  httpError, abort);

    ApiOutcome outcome = classifyResponse(httpOk, httpError, body, true);

    if (outcome.result == ScrobbleResult::SUCCESS && outOutcome && outcome.ignoredCount > 0)
    {
        std::vector<TrackOutcome> outcomes;
        if (extractTrackOutcomes(body.c_str(), outcomes) && outcomes.size() == 1)
            *outOutcome = outcomes.front();
    }

    if (outcome.result == ScrobbleResult::SUCCESS)
    {
        FS_INFO("Last.fm scrobble OK: " << track.artist.c_str() << " - " << track.title.c_str());
    }

    return outcome.result;
}

ScrobbleResult LastfmWebApi::scrobbleBatch(const std::vector<ScrobbleRequest>& requests, abort_callback& abort,
                                           std::vector<TrackOutcome>* outPerTrack)
{
    if (outPerTrack)
        outPerTrack->clear();

#ifdef FS_DEBUG
    static bool tested = (selfTest_extractLastfmApiError(), true);
    (void)tested;
#endif

    if (requests.empty())
        return ScrobbleResult::SUCCESS;

    if (requests.size() > 50)
    {
        FS_INFO("Last.fm scrobble batch too large: " << requests.size());
        return ScrobbleResult::OTHER_ERROR;
    }

    ScrobbleAuth auth;
    const ScrobbleResult authResult = loadScrobbleAuth(auth, "Last.fm scrobble batch");
    if (authResult != ScrobbleResult::SUCCESS)
        return authResult;

    ApiParams params = {
        {"api_key", auth.apiKey},
        {"method", "track.scrobble"},
        {"sk", auth.state.sessionKey},
    };

    const std::time_t now = std::time(nullptr);
    for (std::size_t i = 0; i < requests.size(); ++i)
    {
        if (!appendIndexedScrobbleParams(params, requests[i], i, now))
        {
            FS_INFO("Last.fm scrobble batch: missing artist/title at index " << (unsigned)i);
            return ScrobbleResult::OTHER_ERROR;
        }
    }

    const std::string bodyText = buildSignedFormBody(params, auth.apiSecret);

    pfc::string8 body;
    std::string httpError;

    const bool httpOk = foo_scrobbler::util::httpPostFormToString("https://ws.audioscrobbler.com/2.0/", bodyText, body,
                                                                  httpError, abort);

    ApiOutcome outcome = classifyResponse(httpOk, httpError, body, true);
    if ((outcome.apiError == 8 || (httpOk && !outcome.hasJson)) && requests.size() > 1)
        outcome.result = ScrobbleResult::OTHER_ERROR;

    if (outcome.result == ScrobbleResult::SUCCESS && outPerTrack && outcome.ignoredCount > 0 &&
        (!extractTrackOutcomes(body.c_str(), *outPerTrack) || outPerTrack->size() != requests.size()))
    {
        FS_INFO("Last.fm scrobble batch: per-track list does not match the batch, discarding it.");
        outPerTrack->clear();
    }

    if (outcome.result == ScrobbleResult::SUCCESS)
    {
        if (outcome.ignoredCount > 0)
        {
            const std::size_t ignored = std::min<std::size_t>(outcome.ignoredCount, requests.size());
            FS_INFO("Last.fm scrobble batch partially accepted: " << (unsigned)(requests.size() - ignored) << " of "
                                                                  << (unsigned)requests.size());
        }
        else if (requests.size() == 1)
        {
            const TrackInfo& track = requests.front().track;
            FS_INFO("Last.fm scrobble OK: " << track.artist.c_str() << " - " << track.title.c_str());
        }
        else
        {
            FS_INFO("Last.fm scrobble batch OK: count=" << (unsigned)requests.size());
        }
    }
    else
        FS_INFO("Last.fm scrobble batch failed: result="
                << scrobbleResultToString(outcome.result) << " count=" << (unsigned)requests.size()
                << " apiError=" << outcome.apiError
                << " apiMessage=" << (outcome.apiMessage.empty() ? "<none>" : outcome.apiMessage.c_str()));

    return outcome.result;
}

bool LastfmWebApi::get(const std::string& query, pfc::string8& outBody, abort_callback& abort)
{
    const std::string url = "https://ws.audioscrobbler.com/2.0/?format=json&api_key=" + __key() + query;
    std::string httpError;
    return foo_scrobbler::util::httpGetToString(url.c_str(), outBody, httpError, abort);
}
