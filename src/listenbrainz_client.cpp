//
//  listenbrainz_client.cpp
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#include "listenbrainz_client.h"
#include "listenbrainz.h"
#include "settings.h"
#include "util.h"
#include "version.h"
#include "debug.h"

#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace
{
using foo_scrobbler::util::json::Value;

std::mutex paceMutex;
std::chrono::steady_clock::time_point lastRequest;

bool request(const char* path, const std::string& token, const std::string* json, Value& outReply,
             abort_callback& abort, int retryDelay = 0, bool retryFailure = true)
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
    const bool ok = json ? foo_scrobbler::util::httpPostFormToString(url.c_str(), *json, body, error, abort,
                                                                     "application/json", headers)
                         : foo_scrobbler::util::httpRequestToString("GET", url.c_str(), body, error, abort, headers);
    if (!ok)
    {
        FS_INFO("ListenBrainz HTTP failure: " << (error.empty() ? "unknown error" : error.c_str()));
        return retryFailure && retryDelay >= 1 && retryDelay <= 10 && abort.sleep_ex(retryDelay) &&
               request(path, token, json, outReply, abort, retryDelay + 1, false);
    }

    if (!json && body.is_empty())
        return true;

    int code = 0;
    const bool valid = foo_scrobbler::util::json::parse(body.c_str(), outReply);
    if (!valid)
        FS_INFO("ListenBrainz response is not valid JSON (size=" << body.get_length() << ", " << error.c_str() << ")");
    else if (const Value* value = outReply.at("code"))
        value->asInt(code);

    if ((valid && code < 500) || retryDelay < 1 || retryDelay > 10)
        return valid || json;

    FS_INFO("ListenBrainz retry in " << retryDelay << " s (" << error.c_str() << ")");
    outReply = Value();
    return abort.sleep_ex(retryDelay) && request(path, token, json, outReply, abort, retryDelay + 1);
}

int apiError(const Value& reply, std::string& outMessage, int quietCode = 0)
{
    int code = 0;
    if (const Value* value = reply.at("code"))
        value->asInt(code);
    if (const Value* value = reply.at("error"))
        value->asString(outMessage);

    if (!quietCode || code != quietCode)
        FS_INFO("ListenBrainz API error " << code << (outMessage.empty() ? "" : ": ") << outMessage.c_str());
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

std::string extraMbidsJson(const std::string& packed)
{
    const char* const keys[] = {"release_mbid", "release_group_mbid", "track_mbid", "artist_mbids", "work_mbids"};
    std::string ids[5], token, json;
    std::size_t field = 0;
    for (const char c : packed + "|")
    {
        if (std::isxdigit((unsigned char)c) || c == '-')
        {
            token += c;
            continue;
        }

        if (field < 5 && isUuid(token) && (field >= 3 || ids[field].empty()))
            ids[field] += (ids[field].empty() ? "" : ",") + jsonString(token);
        token.clear();
        field += c == '|';
    }

    for (std::size_t i = 0; i < 5; ++i)
        if (!ids[i].empty())
            json += std::string("\"") + keys[i] + "\":" + (i >= 3 ? "[" + ids[i] + "]" : ids[i]) + ",";
    return json;
}

std::string listenJson(const TrackInfo& track, std::time_t listenedAt)
{
    std::string json = "{";
    if (listenedAt > 0)
        json += "\"listened_at\":" + std::to_string(static_cast<long long>(listenedAt)) + ",";

    json += "\"track_metadata\":{\"artist_name\":" + jsonString(track.artist) +
            ",\"track_name\":" + jsonString(track.title);
    if (!track.album.empty())
        json += ",\"release_name\":" + jsonString(track.album);

    json += ",\"additional_info\":{" + extraMbidsJson(track.extraMbids);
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

bool listenbrainzGet(const std::string& path, Value& outReply, abort_callback& abort)
{
    return request(path.c_str(), listenbrainzToken(), nullptr, outReply, abort, 1);
}

bool ListenBrainzClient::isAuthenticated() const
{
    return listenbrainzIsAuthenticated();
}

bool ListenBrainzClient::hasAccount() const
{
    return listenbrainzIsAuthenticated() || !listenbrainzUsername().empty();
}

bool ListenBrainzClient::isSuspended() const
{
    return scrobblingIsPaused(ScrobbleService::ListenBrainz);
}

ScrobbleResult ListenBrainzClient::submit(const char* path, const std::string& json, abort_callback& abort,
                                          int quietCode, bool batch)
{
    const std::string token = listenbrainzToken();
    if (token.empty())
        return ScrobbleResult::TEMPORARY_ERROR;

    Value reply;
    if (!request(path, token, &json, reply, abort))
        return ScrobbleResult::TEMPORARY_ERROR;

    std::string status;
    const Value* statusValue = reply.at("status");
    if (statusValue && statusValue->asString(status) && status == "ok")
        return ScrobbleResult::SUCCESS;

    std::string message;
    const int code = apiError(reply, message, quietCode);
    if (code == 401)
    {
        std::lock_guard<std::mutex> lock(errorMutex);
        authError = message;
        return ScrobbleResult::INVALID_SESSION;
    }

    if (code == 429)
        return ScrobbleResult::RATE_LIMITED;

    return batch || (code >= 400 && code < 500) ? ScrobbleResult::OTHER_ERROR : ScrobbleResult::TEMPORARY_ERROR;
}

ScrobbleResult ListenBrainzClient::updateNowPlaying(const TrackInfo& track, abort_callback& abort)
{
    const ScrobbleResult result = submit("submit-listens", payloadJson("playing_now", listenJson(track, 0)), abort);
    if (result == ScrobbleResult::SUCCESS)
        FS_DEBUG("ListenBrainz NowPlaying OK.");
    return result;
}

ScrobbleResult ListenBrainzClient::removeNowPlaying(abort_callback& abort)
{
    const ScrobbleResult result = submit("playing-now/delete", "{\"client\":\"" FOOSCROBBLER_NAME "\"}", abort, 404);
    if (result == ScrobbleResult::SUCCESS)
        FS_DEBUG("ListenBrainz NowPlaying removed.");
    return result;
}

ScrobbleResult ListenBrainzClient::scrobble(const TrackInfo& track, double playbackSeconds, std::time_t startTimestamp,
                                            abort_callback& abort, TrackOutcome* outOutcome)
{
    if (outOutcome)
        *outOutcome = TrackOutcome();

    return scrobbleBatch({{track, playbackSeconds, startTimestamp}}, abort, nullptr);
}

ScrobbleResult ListenBrainzClient::scrobbleBatch(const std::vector<ScrobbleRequest>& requests, abort_callback& abort,
                                                 std::vector<TrackOutcome>* outPerTrack)
{
    if (outPerTrack)
        outPerTrack->clear();

    if (requests.empty())
        return ScrobbleResult::SUCCESS;

    const std::time_t now = std::time(nullptr);
    std::string listens;
    for (const auto& request : requests)
        listens += (listens.empty() ? "" : ",") +
                   listenJson(request.track, request.startTimestamp > 0
                                                 ? request.startTimestamp
                                                 : now - static_cast<std::time_t>(request.playbackSeconds));

    const ScrobbleResult result =
        submit("submit-listens", payloadJson(requests.size() == 1 ? "single" : "import", listens), abort, 0,
               requests.size() > 1);

    if (result == ScrobbleResult::SUCCESS && requests.size() == 1)
        FS_INFO("ListenBrainz scrobble OK: " << requests.front().track.artist.c_str() << " - "
                                             << requests.front().track.title.c_str());
    else if (result == ScrobbleResult::SUCCESS)
        FS_INFO("ListenBrainz scrobble batch OK: count=" << (unsigned)requests.size());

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
