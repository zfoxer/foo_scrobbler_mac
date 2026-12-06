//
//  listenbrainz_client.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "listenbrainz_client.h"
#include "listenbrainz.h"
#include "lastfm_state.h"
#include "lastfm_util.h"
#include "version.h"
#include "debug.h"

#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace
{
using lastfm::util::json::Value;

std::mutex paceMutex;
std::chrono::steady_clock::time_point lastRequest;

bool request(const char* path, const std::string& token, const std::string* json, Value& outReply,
             abort_callback& abort)
{
    {
        std::lock_guard<std::mutex> lock(paceMutex);
        const std::chrono::duration<double> wait =
            lastRequest + std::chrono::seconds(1) - std::chrono::steady_clock::now();
        if (wait.count() > 0 && !abort.sleep_ex(wait.count()))
            return false;
        lastRequest = std::chrono::steady_clock::now();
    }

    const std::string url = std::string("https://api.listenbrainz.org/1/") + path;
    const std::vector<std::string> headers = {"Authorization: Token " + token,
                                              "User-Agent: foo_scrobbler/" FOOSCROBBLER_VERSION
                                              " ( https://github.com/zfoxer/foo_scrobbler )"};

    pfc::string8 body;
    std::string error;
    const bool ok =
        json ? lastfm::util::httpPostFormToString(url.c_str(), *json, body, error, abort, "application/json", headers)
             : lastfm::util::httpRequestToString("GET", url.c_str(), body, error, abort, headers);
    if (!ok)
    {
        LFM_INFO("ListenBrainz HTTP failure: " << (error.empty() ? "unknown error" : error.c_str()));
        return false;
    }

    if (!lastfm::util::json::parse(body.c_str(), outReply))
    {
        LFM_INFO("ListenBrainz response is not valid JSON (size=" << body.get_length() << ")");
        return false;
    }

    return true;
}

int apiError(const Value& reply, std::string& outMessage, int quietCode = 0)
{
    int code = 0;
    if (const Value* value = reply.at("code"))
        value->asInt(code);
    if (const Value* value = reply.at("error"))
        value->asString(outMessage);

    if (!quietCode || code != quietCode)
        LFM_INFO("ListenBrainz API error " << code << (outMessage.empty() ? "" : ": ") << outMessage.c_str());
    return code;
}

std::string jsonString(const std::string& value)
{
    std::string out = "\"";
    for (const unsigned char c : value)
    {
        if (c == '"' || c == '\\')
            out += '\\';

        if (c < 0x20)
        {
            char escaped[8];
            std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
            out += escaped;
        }
        else
            out += static_cast<char>(c);
    }
    return out + "\"";
}

bool isUuid(const std::string& value)
{
    if (value.size() != 36)
        return false;

    for (std::size_t i = 0; i < value.size(); ++i)
        if ((i == 8 || i == 13 || i == 18 || i == 23) ? value[i] != '-' : !std::isxdigit((unsigned char)value[i]))
            return false;

    return true;
}

std::string listenJson(const LastfmTrackInfo& track, std::time_t listenedAt)
{
    std::string json = "{";
    if (listenedAt > 0)
        json += "\"listened_at\":" + std::to_string(static_cast<long long>(listenedAt)) + ",";

    json += "\"track_metadata\":{\"artist_name\":" + jsonString(track.artist) +
            ",\"track_name\":" + jsonString(track.title);
    if (!track.album.empty())
        json += ",\"release_name\":" + jsonString(track.album);

    json += ",\"additional_info\":{";
    if (isUuid(track.mbid))
        json += "\"recording_mbid\":" + jsonString(track.mbid) + ",";

    const long long durationMs = std::llround(track.durationSeconds * 1000.0);
    if (durationMs > 0)
        json += "\"duration_ms\":" + std::to_string(durationMs) + ",";

    return json + "\"media_player\":\"foobar2000\",\"submission_client\":\"" FOOSCROBBLER_NAME
                  "\",\"submission_client_version\":\"" FOOSCROBBLER_VERSION "\"}}}";
}

std::string payloadJson(const char* type, const std::string& listens)
{
    return std::string("{\"listen_type\":\"") + type + "\",\"payload\":[" + listens + "]}";
}
} // namespace

ListenBrainzTokenCheck listenbrainzValidateToken(const std::string& token, std::string& outUser, abort_callback& abort)
{
    Value reply;
    if (!request("validate-token", token, nullptr, reply, abort))
        return ListenBrainzTokenCheck::Failed;

    const Value* valid = reply.at("valid");
    if (!valid || valid->type != Value::Type::Bool)
    {
        std::string message;
        apiError(reply, message);
        return ListenBrainzTokenCheck::Failed;
    }

    if (!valid->boolean)
        return ListenBrainzTokenCheck::Invalid;

    const Value* user = reply.at("user_name");
    return user && user->asString(outUser) && !outUser.empty() ? ListenBrainzTokenCheck::Valid
                                                               : ListenBrainzTokenCheck::Failed;
}

bool ListenBrainzClient::isAuthenticated() const
{
    return listenbrainzIsAuthenticated();
}

bool ListenBrainzClient::isSuspended() const
{
    return lastfmIsSuspended();
}

LastfmScrobbleResult ListenBrainzClient::submit(const char* path, const std::string& json, abort_callback& abort,
                                                int quietCode)
{
    const std::string token = listenbrainzToken();
    if (token.empty())
        return LastfmScrobbleResult::TEMPORARY_ERROR;

    Value reply;
    if (!request(path, token, &json, reply, abort))
        return LastfmScrobbleResult::TEMPORARY_ERROR;

    std::string status;
    const Value* statusValue = reply.at("status");
    if (statusValue && statusValue->asString(status) && status == "ok")
        return LastfmScrobbleResult::SUCCESS;

    std::string message;
    const int code = apiError(reply, message, quietCode);
    if (code == 401)
    {
        std::lock_guard<std::mutex> lock(errorMutex);
        authError = message;
        return LastfmScrobbleResult::INVALID_SESSION;
    }

    if (code == 429)
        return LastfmScrobbleResult::RATE_LIMITED;

    return code >= 400 && code < 500 ? LastfmScrobbleResult::OTHER_ERROR : LastfmScrobbleResult::TEMPORARY_ERROR;
}

LastfmScrobbleResult ListenBrainzClient::updateNowPlaying(const LastfmTrackInfo& track, abort_callback& abort)
{
    const LastfmScrobbleResult result =
        submit("submit-listens", payloadJson("playing_now", listenJson(track, 0)), abort);
    if (result == LastfmScrobbleResult::SUCCESS)
        LFM_DEBUG("ListenBrainz NowPlaying OK.");
    return result;
}

LastfmScrobbleResult ListenBrainzClient::removeNowPlaying(abort_callback& abort)
{
    const LastfmScrobbleResult result =
        submit("playing-now/delete", "{\"client\":\"" FOOSCROBBLER_NAME "\"}", abort, 404);
    if (result == LastfmScrobbleResult::SUCCESS)
        LFM_DEBUG("ListenBrainz NowPlaying removed.");
    return result;
}

LastfmScrobbleResult ListenBrainzClient::scrobble(const LastfmTrackInfo& track, double playbackSeconds,
                                                  std::time_t startTimestamp, abort_callback& abort,
                                                  LastfmTrackOutcome* outOutcome)
{
    if (outOutcome)
        *outOutcome = LastfmTrackOutcome();

    return scrobbleBatch({{track, playbackSeconds, startTimestamp}}, abort, nullptr);
}

LastfmScrobbleResult ListenBrainzClient::scrobbleBatch(const std::vector<LastfmScrobbleRequest>& requests,
                                                       abort_callback& abort,
                                                       std::vector<LastfmTrackOutcome>* outPerTrack)
{
    if (outPerTrack)
        outPerTrack->clear();

    if (requests.empty())
        return LastfmScrobbleResult::SUCCESS;

    const std::time_t now = std::time(nullptr);
    std::string listens;
    for (const auto& request : requests)
        listens += (listens.empty() ? "" : ",") +
                   listenJson(request.track, request.startTimestamp > 0
                                                 ? request.startTimestamp
                                                 : now - static_cast<std::time_t>(request.playbackSeconds));

    const LastfmScrobbleResult result =
        submit("submit-listens", payloadJson(requests.size() == 1 ? "single" : "import", listens), abort);

    if (result == LastfmScrobbleResult::SUCCESS && requests.size() == 1)
        LFM_INFO("ListenBrainz scrobble OK: " << requests.front().track.artist.c_str() << " - "
                                              << requests.front().track.title.c_str());
    else if (result == LastfmScrobbleResult::SUCCESS)
        LFM_INFO("ListenBrainz scrobble batch OK: count=" << (unsigned)requests.size());

    return result;
}

void ListenBrainzClient::logout()
{
    listenbrainzClearAuthentication(ListenBrainzFlow::Rejected);
}

std::string ListenBrainzClient::sessionError() const
{
    std::lock_guard<std::mutex> lock(errorMutex);
    return authError;
}
