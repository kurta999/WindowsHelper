#include "MqttConfig.hpp"
#include "utils/HexBytes.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>

namespace mqtt
{
namespace
{
using Json = nlohmann::json;

Json ParseJson(std::string_view text)
{
    return Json::parse(text, [](int depth, Json::parse_event_t, Json&)
    {
        if(depth > 128)
            throw std::invalid_argument("JSON nesting exceeds 128 levels.");
        return true;
    });
}

void Require(bool valid, const char* message)
{
    if(!valid)
        throw std::invalid_argument(message);
}

bool MqttString(std::string_view text)
{
    return text.size() <= 65535 && ValidUtf8(text);
}

bool InRange(int64_t value, int64_t first, int64_t last)
{
    return value >= first && value <= last;
}

void ValidateProperties(const UserProperties& properties)
{
    Require(properties.size() <= 64, "Use at most 64 properties.");
    std::size_t bytes = 0;
    for(const auto& [name, value] : properties)
    {
        Require(MqttString(name) && MqttString(value), "Properties must be valid MQTT UTF-8 strings.");
        bytes += name.size() + value.size();
    }
    Require(bytes <= 65535, "Combined property text is too large.");
}

bool BrokerUri(std::string_view uri)
{
    const auto schemeEnd = uri.find("://");
    if(schemeEnd == uri.npos || uri.find_first_of(" \r\n\t#") != uri.npos || !MqttString(uri))
        return false;
    const auto scheme = uri.substr(0, schemeEnd);
    const bool websocket = scheme == "ws" || scheme == "wss";
    if(!websocket && scheme != "tcp" && scheme != "ssl" && scheme != "mqtt" && scheme != "mqtts")
        return false;
    const auto endpoint = uri.substr(schemeEnd + 3);
    const auto path = endpoint.find_first_of("/?");
    const auto authority = endpoint.substr(0, path);
    return !authority.empty() && authority.find('@') == authority.npos && (websocket || path == endpoint.npos);
}

bool FilterLevels(std::string_view filter)
{
    while(true)
    {
        const auto delimiter = filter.find('/');
        const auto level = filter.substr(0, delimiter);
        if(level == "#")
            return delimiter == filter.npos;
        if(level != "+" && level.find_first_of("+#") != level.npos)
            return false;
        if(delimiter == filter.npos)
            return true;
        filter.remove_prefix(delimiter + 1);
    }
}
}

static void to_json(Json& json, const Publish& value)
{
    json = {
        {"topic", value.topic}, {"payloadHex", EncodeHex(value.payload)}, {"qos", value.qos},
        {"retain", value.retain}, {"expiry", value.expiry}, {"contentType", value.contentType},
        {"responseTopic", value.responseTopic}, {"correlationHex", value.correlationHex},
        {"utf8Payload", value.utf8Payload}, {"userProperties", value.userProperties}
    };
}

static void from_json(const Json& json, Publish& value)
{
    value.topic = json.value("topic", std::string{});
    value.payload = DecodeHex(json.value("payloadHex", std::string{}));
    value.qos = json.value("qos", 0);
    value.retain = json.value("retain", false);
    value.expiry = json.value("expiry", int64_t{-1});
    value.contentType = json.value("contentType", std::string{});
    value.responseTopic = json.value("responseTopic", std::string{});
    value.correlationHex = json.value("correlationHex", std::string{});
    value.utf8Payload = json.value("utf8Payload", false);
    value.userProperties = json.value("userProperties", UserProperties{});
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Subscription, filter, group, qos, enabled,
    noLocal, retainAsPublished, retainHandling, subscriptionId)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(PublishTemplate, name, encoding, message)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Watch, name, topic, jsonPointer, staleSeconds)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Profile, id, name, uri, clientId, username,
    rememberSecrets, mqtt5, cleanStart, autoConnect, reconnect, reconnectMin, reconnectMax, keepAlive,
    connectTimeout, sessionExpiry, receiveMaximum, maximumPacketBytes, caFile, clientCertificate,
    clientKey, proxy, secureProxy, connectProperties, willEnabled, willDelay, will, queueMessages,
    queueExpiry, subscriptions, confirmedSubscriptions, templates, watches)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Secrets, password, keyPassword, webSocketHeaders)

std::string NewId()
{
    std::random_device random;
    std::array<char, 12> bytes{};
    for(auto& byte : bytes)
        byte = static_cast<char>(random() & 0xff);
    return EncodeHex({bytes.data(), bytes.size()});
}

bool ValidUtf8(std::string_view text, bool allowNull)
{
    for(std::size_t i = 0; i < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[i++]);
        if(lead < 0x80)
        {
            if(!allowNull && lead == 0)
                return false;
            continue;
        }
        const int width = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        if(lead < 0xc2 || lead > 0xf4 || text.size() - i < static_cast<std::size_t>(width - 1))
            return false;
        uint32_t codepoint = lead & (0x7f >> width);
        for(int j = 1; j < width; ++j)
        {
            const auto continuation = static_cast<unsigned char>(text[i++]);
            if((continuation & 0xc0) != 0x80)
                return false;
            codepoint = (codepoint << 6) | (continuation & 0x3f);
        }
        if((width == 3 && codepoint < 0x800) || (width == 4 && codepoint < 0x10000)
            || codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff))
            return false;
    }
    return true;
}

bool IsTopic(std::string_view topic)
{
    return !topic.empty() && topic.find_first_of("+#") == topic.npos && MqttString(topic);
}

bool IsFilter(std::string_view filter)
{
    if(filter.empty() || !MqttString(filter))
        return false;
    if(filter.starts_with("$share/"))
    {
        filter.remove_prefix(7);
        const auto split = filter.find('/');
        const auto group = filter.substr(0, split);
        if(split == filter.npos || split + 1 == filter.size() || group.empty()
            || group.find_first_of("+#") != group.npos)
            return false;
        filter.remove_prefix(split + 1);
    }
    return FilterLevels(filter);
}

std::string EncodeHex(std::string_view bytes)
{
    constexpr std::string_view digits = "0123456789abcdef";
    std::string hex;
    hex.reserve(bytes.size() * 2);
    for(unsigned char byte : bytes)
    {
        hex.push_back(digits[byte >> 4]);
        hex.push_back(digits[byte & 15]);
    }
    return hex;
}

std::string DecodeHex(std::string_view text, std::size_t limit)
{
    std::string bytes;
    bytes.reserve(std::min(text.size() / 2, limit));
    int high = -1;
    for(char c : text)
    {
        if(c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '.')
            continue;
        const auto digit = utils::HexDigit(c);
        Require(digit.has_value(), "Hex data contains an invalid digit.");
        if(high < 0)
            high = *digit;
        else
        {
            Require(bytes.size() < limit, "Hex data exceeds the configured size limit.");
            bytes.push_back(static_cast<char>((high << 4) | *digit));
            high = -1;
        }
    }
    Require(high < 0, "Hex data must contain complete bytes.");
    return bytes;
}

std::string JsonFormat(std::string_view text)
{
    return ParseJson(text).dump(2);
}

UserProperties ParseProperties(std::string_view text)
{
    if(text.empty())
        return {};
    auto properties = ParseJson(text).get<UserProperties>();
    ValidateProperties(properties);
    return properties;
}

std::string FormatProperties(const UserProperties& properties)
{
    return properties.empty() ? std::string{} : Json(properties).dump(2);
}

double WatchValue(std::string_view payload, std::string_view pointer)
{
    if(!pointer.empty())
        return ParseJson(payload).at(Json::json_pointer(std::string(pointer))).get<double>();
    double number = 0;
    while(!payload.empty() && std::string_view(" \t\r\n").find(payload.front()) != payload.npos)
        payload.remove_prefix(1);
    while(!payload.empty() && std::string_view(" \t\r\n").find(payload.back()) != payload.npos)
        payload.remove_suffix(1);
    if(!payload.empty())
    {
        const auto [end, error] = std::from_chars(payload.data(), payload.data() + payload.size(), number);
        if(error == std::errc{} && end == payload.data() + payload.size() && std::isfinite(number))
            return number;
    }
    throw std::invalid_argument("Payload is not a finite number.");
}

void Validate(const Publish& value, bool mqtt5)
{
    Require(IsTopic(value.topic), "Enter a valid publish topic without wildcards.");
    Require(InRange(value.qos, 0, 2), "QoS must be between 0 and 2.");
    Require(value.payload.size() <= MaxPayload, "The payload exceeds 4 MiB.");
    Require(InRange(value.expiry, -1, std::numeric_limits<uint32_t>::max()), "Invalid message expiry.");
    Require(MqttString(value.contentType), "Invalid content type.");
    Require(value.responseTopic.empty() || IsTopic(value.responseTopic), "Invalid response topic.");
    (void)DecodeHex(value.correlationHex, 65535);
    ValidateProperties(value.userProperties);
    Require(!value.utf8Payload || ValidUtf8(value.payload, true), "Payload is not valid UTF-8.");
    Require(mqtt5 || (value.expiry == -1 && value.contentType.empty() && value.responseTopic.empty()
        && value.correlationHex.empty() && !value.utf8Payload && value.userProperties.empty()),
        "Publish properties require MQTT 5.");
}

void Validate(const Subscription& value, bool mqtt5)
{
    Require(IsFilter(value.filter), "Enter a valid MQTT topic filter.");
    Require(MqttString(value.group), "Invalid subscription group name.");
    Require(InRange(value.qos, 0, 2) && InRange(value.retainHandling, 0, 2)
        && InRange(value.subscriptionId, 0, 268435455), "Invalid subscription options.");
    Require(!value.noLocal || !value.filter.starts_with("$share/"),
        "No Local cannot be used with a shared subscription.");
    Require(mqtt5 || (!value.noLocal && !value.retainAsPublished && value.retainHandling == 0
        && value.subscriptionId == 0), "These subscription options require MQTT 5.");
}

void Validate(const Watch& value)
{
    Require(!value.name.empty() && MqttString(value.name) && IsTopic(value.topic),
        "Enter a watch name and a valid topic.");
    Require(InRange(value.staleSeconds, 1, 86400), "Stale time must be between 1 and 86400 seconds.");
    (void)Json::json_pointer(value.jsonPointer);
}

void Validate(const Profile& profile)
{
    Require(!profile.id.empty() && profile.id.size() <= 48
        && profile.id.find_first_not_of("0123456789abcdef") == profile.id.npos, "Invalid profile ID.");
    Require(!profile.name.empty() && MqttString(profile.name), "Enter a profile name.");
    Require(BrokerUri(profile.uri), "Enter a tcp://, ssl://, ws://, or wss:// broker URI without credentials.");
    Require(!profile.clientId.empty() && MqttString(profile.clientId), "Enter a valid client ID.");
    Require(MqttString(profile.username), "Invalid MQTT user name.");
    Require(InRange(profile.keepAlive, 0, 65535) && InRange(profile.connectTimeout, 1, 120),
        "Invalid keepalive or connect timeout.");
    Require(InRange(profile.reconnectMin, 1, 3600) && InRange(profile.reconnectMax, profile.reconnectMin, 3600),
        "Invalid reconnect delay range.");
    Require(InRange(profile.sessionExpiry, 0, std::numeric_limits<uint32_t>::max())
        && InRange(profile.willDelay, 0, std::numeric_limits<uint32_t>::max()), "Invalid session or Will expiry.");
    Require(InRange(profile.receiveMaximum, 1, 65535) && InRange(profile.maximumPacketBytes, 256, MaxPayload),
        "Invalid receive maximum or packet limit.");
    Require(InRange(profile.queueMessages, 0, 10000) && InRange(profile.queueExpiry, 1, 86400),
        "Invalid offline queue size or expiry.");
    Require(profile.clientCertificate.empty() == profile.clientKey.empty(),
        "Specify both the client certificate and private key.");
    for(const auto* path : {&profile.caFile, &profile.clientCertificate, &profile.clientKey, &profile.proxy,
        &profile.secureProxy})
        Require(MqttString(*path), "Invalid certificate path or proxy address.");
    for(const auto* proxy : {&profile.proxy, &profile.secureProxy})
        Require(proxy->find('@') == proxy->npos, "Proxy addresses must not embed credentials.");
    ValidateProperties(profile.connectProperties);
    Require(profile.mqtt5 || profile.connectProperties.empty(), "CONNECT properties require MQTT 5.");
    if(profile.willEnabled)
    {
        Validate(profile.will, profile.mqtt5);
        Require(profile.will.payload.size() <= 65535, "The Will payload exceeds 65535 bytes.");
        Require(profile.mqtt5 || profile.willDelay == 0, "Will Delay requires MQTT 5.");
    }
    for(const auto* list : {&profile.subscriptions, &profile.confirmedSubscriptions})
    {
        Require(list->size() <= MaxSubscriptions, "Too many subscriptions in a profile.");
        std::set<std::string_view> filters;
        for(const auto& sub : *list)
        {
            Validate(sub, profile.mqtt5);
            Require(filters.insert(sub.filter).second, "A topic filter is listed more than once.");
        }
    }
    Require(profile.templates.size() <= MaxTemplates && profile.watches.size() <= MaxWatches,
        "Too many publish templates or watches.");
    for(const auto& item : profile.templates)
    {
        Require(!item.name.empty() && MqttString(item.name), "Enter a publish template name.");
        Require(item.encoding == "UTF-8" || item.encoding == "JSON" || item.encoding == "Hex",
            "Invalid publish template encoding.");
        Validate(item.message, profile.mqtt5);
    }
    for(const auto& item : profile.watches)
        Validate(item);
}

std::vector<Profile> ReadWorkspace(std::string_view text)
{
    Require(text.size() <= MaxWorkspaceBytes, "The MQTT workspace exceeds 32 MiB.");
    const auto root = ParseJson(text);
    Require(root.value("version", 0) == 1, "Unsupported MQTT workspace version.");
    const auto& entries = root.at("profiles");
    Require(entries.is_array() && entries.size() <= MaxProfiles, "Invalid MQTT profile list.");
    auto profiles = entries.get<std::vector<Profile>>();
    std::set<std::string_view> ids;
    for(const auto& profile : profiles)
    {
        Validate(profile);
        Require(ids.insert(profile.id).second, "Duplicate MQTT profile ID.");
    }
    return profiles;
}

std::string WriteWorkspace(const std::vector<Profile>& profiles, bool portable)
{
    Json entries = Json::array();
    for(const auto& profile : profiles)
    {
        Json value = profile;
        if(portable)
        {
            value.erase("confirmedSubscriptions");
            value.erase("rememberSecrets");
            value.erase("autoConnect");
        }
        entries.push_back(std::move(value));
    }
    auto text = Json{{"version", 1}, {"profiles", std::move(entries)}}.dump(2);
    Require(text.size() <= MaxWorkspaceBytes, "The MQTT workspace exceeds 32 MiB.");
    return text;
}

std::string WriteSecrets(const Secrets& secrets)
{
    return Json(secrets).dump();
}

Secrets ReadSecrets(std::string_view json)
{
    return ParseJson(json).get<Secrets>();
}
}
