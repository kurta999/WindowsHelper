#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mqtt
{
constexpr std::size_t MaxPayload = 4 * 1024 * 1024;
constexpr std::size_t MaxProfiles = 32;
constexpr std::size_t MaxSubscriptions = 256;
constexpr std::size_t MaxTemplates = 128;
constexpr std::size_t MaxWatches = 128;
constexpr std::size_t MaxWorkspaceBytes = 32 * 1024 * 1024;

using UserProperties = std::vector<std::pair<std::string, std::string>>;

struct Publish
{
    std::string topic{};
    std::string payload{};
    int qos = 0;
    bool retain = false;
    int64_t expiry = -1;
    std::string contentType{};
    std::string responseTopic{};
    std::string correlationHex{};
    bool utf8Payload = false;
    UserProperties userProperties{};
};

struct Subscription
{
    std::string filter;
    std::string group;
    int qos = 0;
    bool enabled = true;
    bool noLocal = false;
    bool retainAsPublished = false;
    int retainHandling = 0;
    int subscriptionId = 0;

    bool operator==(const Subscription&) const = default;
};

struct PublishTemplate
{
    std::string name;
    std::string encoding = "UTF-8";
    Publish message;
};

struct Watch
{
    std::string name;
    std::string topic;
    std::string jsonPointer;
    int staleSeconds = 10;
};

struct Profile
{
    std::string id;
    std::string name;
    std::string uri = "tcp://127.0.0.1:1883";
    std::string clientId;
    std::string username;
    bool rememberSecrets = false;
    bool mqtt5 = true;
    bool cleanStart = true;
    bool autoConnect = false;
    bool reconnect = true;
    int reconnectMin = 1;
    int reconnectMax = 30;
    int keepAlive = 30;
    int connectTimeout = 10;
    int64_t sessionExpiry = 0;
    int receiveMaximum = 32;
    int maximumPacketBytes = static_cast<int>(MaxPayload);
    std::string caFile;
    std::string clientCertificate;
    std::string clientKey;
    std::string proxy;
    std::string secureProxy;
    UserProperties connectProperties;
    bool willEnabled = false;
    int64_t willDelay = 0;
    Publish will;
    int queueMessages = 0;
    int queueExpiry = 60;
    std::vector<Subscription> subscriptions;
    std::vector<Subscription> confirmedSubscriptions;
    std::vector<PublishTemplate> templates;
    std::vector<Watch> watches;
};

struct Secrets
{
    std::string password{};
    std::string keyPassword{};
    UserProperties webSocketHeaders{};
};

[[nodiscard]] std::string NewId();
[[nodiscard]] bool ValidUtf8(std::string_view text, bool allowNull = false);
[[nodiscard]] bool IsTopic(std::string_view topic);
[[nodiscard]] bool IsFilter(std::string_view filter);
[[nodiscard]] std::string EncodeHex(std::string_view bytes);
[[nodiscard]] std::string DecodeHex(std::string_view text, std::size_t limit = MaxPayload);
[[nodiscard]] std::string JsonFormat(std::string_view text);
[[nodiscard]] UserProperties ParseProperties(std::string_view text);
[[nodiscard]] std::string FormatProperties(const UserProperties& properties);
[[nodiscard]] double WatchValue(std::string_view payload, std::string_view pointer);

void Validate(const Profile& profile);
void Validate(const Publish& publish, bool mqtt5);
void Validate(const Subscription& subscription, bool mqtt5);
void Validate(const Watch& watch);

[[nodiscard]] std::vector<Profile> ReadWorkspace(std::string_view json);
[[nodiscard]] std::string WriteWorkspace(const std::vector<Profile>& profiles, bool portable = false);
[[nodiscard]] std::string WriteSecrets(const Secrets& secrets);
[[nodiscard]] Secrets ReadSecrets(std::string_view json);
}
