#include "MqttClient.hpp"

#include <MQTTAsync.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <set>
#include <stdexcept>

namespace mqtt
{
namespace
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr std::size_t MailboxBytes = 8 * 1024 * 1024;
constexpr std::size_t QueueBytes = 16 * 1024 * 1024;
constexpr std::size_t Outstanding = 128;

std::string ErrorText(int code)
{
    const char* text = MQTTAsync_strerror(code);
    return text ? text : "MQTT operation failed";
}

std::string ReasonText(int reason)
{
    const char* text = MQTTReasonCode_toString(static_cast<MQTTReasonCodes>(reason));
    return text ? text : "Broker response";
}

struct Properties
{
    MQTTProperties values = MQTTProperties_initializer;
    Properties() = default;
    Properties(const Properties&) = delete;
    Properties& operator=(const Properties&) = delete;
    ~Properties() { MQTTProperties_free(&values); }

    void Add(const MQTTProperty& property)
    {
        if(MQTTProperties_add(&values, &property) != 0)
            throw std::runtime_error("Cannot allocate MQTT properties.");
    }

    void Number(MQTTPropertyCodes code, uint32_t value)
    {
        MQTTProperty property{};
        property.identifier = code;
        switch(MQTTProperty_getType(code))
        {
        case MQTTPROPERTY_TYPE_BYTE: property.value.byte = static_cast<unsigned char>(value); break;
        case MQTTPROPERTY_TYPE_TWO_BYTE_INTEGER: property.value.integer2 = static_cast<unsigned short>(value); break;
        default: property.value.integer4 = value; break;
        }
        Add(property);
    }

    void String(MQTTPropertyCodes code, const std::string& value, const std::string& second = {})
    {
        MQTTProperty property{};
        property.identifier = code;
        property.value.data = {static_cast<int>(value.size()), const_cast<char*>(value.data())};
        property.value.value = {static_cast<int>(second.size()), const_cast<char*>(second.data())};
        Add(property);
    }

    void User(const UserProperties& properties)
    {
        for(const auto& [name, value] : properties)
            String(MQTTPROPERTY_CODE_USER_PROPERTY, name, value);
    }

    void Message(const Publish& message)
    {
        if(message.expiry >= 0)
            Number(MQTTPROPERTY_CODE_MESSAGE_EXPIRY_INTERVAL, static_cast<uint32_t>(message.expiry));
        if(message.utf8Payload)
            Number(MQTTPROPERTY_CODE_PAYLOAD_FORMAT_INDICATOR, 1);
        if(!message.contentType.empty())
            String(MQTTPROPERTY_CODE_CONTENT_TYPE, message.contentType);
        if(!message.responseTopic.empty())
            String(MQTTPROPERTY_CODE_RESPONSE_TOPIC, message.responseTopic);
        if(!message.correlationHex.empty())
            String(MQTTPROPERTY_CODE_CORRELATION_DATA, DecodeHex(message.correlationHex, 65535));
        User(message.userProperties);
    }
};

std::string CopyString(MQTTLenString value)
{
    if(value.len <= 0 || !value.data)
        return {};
    return std::string(value.data, static_cast<std::size_t>(value.len));
}

std::string DisplayProperties(const MQTTProperties& properties)
{
    UserProperties fields;
    for(int i = 0; i < std::min(properties.count, 64); ++i)
    {
        const auto& property = properties.array[i];
        const char* label = MQTTPropertyName(property.identifier);
        const int type = MQTTProperty_getType(property.identifier);
        std::string name = label ? label : "Unknown property";
        std::string value;
        switch(type)
        {
        case MQTTPROPERTY_TYPE_BYTE: value = std::to_string(property.value.byte); break;
        case MQTTPROPERTY_TYPE_TWO_BYTE_INTEGER: value = std::to_string(property.value.integer2); break;
        case MQTTPROPERTY_TYPE_FOUR_BYTE_INTEGER:
        case MQTTPROPERTY_TYPE_VARIABLE_BYTE_INTEGER: value = std::to_string(property.value.integer4); break;
        case MQTTPROPERTY_TYPE_BINARY_DATA: value = EncodeHex(CopyString(property.value.data)); break;
        case MQTTPROPERTY_TYPE_UTF_8_STRING_PAIR:
            name += " " + CopyString(property.value.data);
            value = CopyString(property.value.value);
            break;
        case MQTTPROPERTY_TYPE_UTF_8_ENCODED_STRING: value = CopyString(property.value.data); break;
        default: continue;
        }
        if(name.size() + value.size() > 8192)
            value = "(property exceeds display limit)";
        if(name.size() > 1024)
            name = "(long property name)";
        if(!ValidUtf8(value))
            value = EncodeHex(value);
        if(!ValidUtf8(name))
            name = EncodeHex(name);
        fields.emplace_back(std::move(name), std::move(value));
    }
    return FormatProperties(fields);
}

std::string WireUri(std::string uri)
{
    if(uri.starts_with("mqtt://"))
        uri.replace(0, 4, "tcp");
    else if(uri.starts_with("mqtts://"))
        uri.replace(0, 5, "ssl");
    return uri;
}

void Check(int result)
{
    if(result != MQTTASYNC_SUCCESS)
        throw std::runtime_error(ErrorText(result));
}

bool PermanentRejection(int reason, bool mqtt5)
{
    if(!mqtt5)
        return reason == 1 || reason == 2 || reason == 4 || reason == 5;
    return reason == 0x84 || reason == 0x85 || reason == 0x86 || reason == 0x87
        || reason == 0x8a || reason == 0x8c || reason == 0x8e;
}

std::size_t EventBytes(const Event& event)
{
    return event.topic.size() + event.payload.size() + event.properties.size()
        + event.result.size() + event.correlationHex.size() + sizeof(Event);
}

std::size_t PublishBytes(const Publish& message)
{
    std::size_t bytes = sizeof(Publish) + message.payload.size() + message.topic.size()
        + message.contentType.size() + message.responseTopic.size() + message.correlationHex.size();
    for(const auto& [name, value] : message.userProperties)
        bytes += sizeof(UserProperties::value_type) + name.size() + value.size();
    return bytes;
}

bool SameWireSubscription(const Subscription& left, const Subscription& right)
{
    return left.filter == right.filter && left.qos == right.qos && left.noLocal == right.noLocal
        && left.retainAsPublished == right.retainAsPublished && left.retainHandling == right.retainHandling
        && left.subscriptionId == right.subscriptionId;
}
}

struct Client::Impl
{
    enum class Operation { Publish, Subscribe, Unsubscribe };
    enum class Link { Connected, ConnectFailed, Lost, Closed };

    struct LinkEvent
    {
        Link type;
        Event event;
    };

    struct Pending
    {
        Operation operation;
        Event event;
        Subscription subscription;
        unsigned int generation = 0;
        std::size_t bytes = 0;
        bool success = false;
        std::atomic<bool> ready = false;

        void Finish(bool ok, int reason, const char* message, const MQTTProperties* properties) noexcept
        {
            success = ok;
            event.timestamp = std::chrono::system_clock::now();
            event.reason = reason;
            try
            {
                if(message)
                    event.result = message;
                if(properties)
                    event.properties = DisplayProperties(*properties);
            }
            catch(...)
            {
                // Preserve completion state even when diagnostics cannot be allocated.
            }
            ready.store(true, std::memory_order_release);
        }

        static void Success(void* context, MQTTAsync_successData* response) noexcept
        {
            auto& self = *static_cast<Pending*>(context);
            const int qos = response && self.operation == Operation::Subscribe ? response->alt.qos : -1;
            self.Finish(qos != 0x80, qos, nullptr, nullptr);
        }

        static void Failure(void* context, MQTTAsync_failureData* response) noexcept
        {
            static_cast<Pending*>(context)->Finish(false, response ? response->code : -1,
                response ? response->message : nullptr, nullptr);
        }

        static void Success5(void* context, MQTTAsync_successData5* response) noexcept
        {
            auto& self = *static_cast<Pending*>(context);
            const int reason = response ? static_cast<int>(response->reasonCode) : -1;
            self.Finish(reason < 0x80, reason, nullptr, response ? &response->properties : nullptr);
        }

        static void Failure5(void* context, MQTTAsync_failureData5* response) noexcept
        {
            const int reason = response && response->reasonCode
                ? static_cast<int>(response->reasonCode) : response ? response->code : -1;
            static_cast<Pending*>(context)->Finish(false, reason, response ? response->message : nullptr,
                response ? &response->properties : nullptr);
        }
    };

    struct Queued
    {
        Publish message;
        std::string requestId;
        Clock::time_point expires;
        std::size_t bytes;
    };

    explicit Impl(Profile settings, Secrets credentials)
        : profile(std::move(settings)), secrets(std::move(credentials)), delay(profile.reconnectMin),
          confirmed(profile.confirmedSubscriptions)
    {
        Validate(profile);
        if(secrets.password.size() > 65535 || !ValidUtf8(secrets.keyPassword)
            || secrets.webSocketHeaders.size() > 64)
            throw std::invalid_argument("Invalid connection credentials.");
        for(const auto& [name, value] : secrets.webSocketHeaders)
        {
            constexpr std::string_view chars = "!#$%&'*+-.^_\x60|~0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
            if(name.empty() || name.find_first_not_of(chars) != name.npos ||
                value.find_first_of("\r\n") != value.npos || !ValidUtf8(value))
                throw std::invalid_argument("Invalid WebSocket header.");
            headers.push_back({name.c_str(), value.c_str()});
        }
        if(!headers.empty())
            headers.push_back({nullptr, nullptr});
    }

    ~Impl()
    {
        if(handle)
            MQTTAsync_destroy(&handle);
    }

    void PushLink(Link type, int reason, bool session, const char* text,
        const MQTTProperties* properties = nullptr) noexcept
    {
        try
        {
            Event event;
            event.reason = reason;
            event.sessionPresent = session;
            if(text)
                event.result = text;
            if(properties)
                event.properties = DisplayProperties(*properties);
            std::lock_guard lock(mutex);
            if(type == Link::ConnectFailed && !tlsDiagnostic.empty())
            {
                if(!event.result.empty())
                    event.result += " ";
                event.result += tlsDiagnostic;
            }
            if(type == Link::ConnectFailed || type == Link::Connected)
                tlsDiagnostic.clear();
            links.push_back({type, std::move(event)});
        }
        catch(...) {}
    }

    static void Connected(void* context, MQTTAsync_successData* reply) noexcept
    {
        static_cast<Impl*>(context)->PushLink(Link::Connected, 0,
            reply && reply->alt.connect.sessionPresent, nullptr);
    }

    static void Connected5(void* context, MQTTAsync_successData5* reply) noexcept
    {
        static_cast<Impl*>(context)->PushLink(Link::Connected, reply ? reply->reasonCode : 0,
            reply && reply->alt.connect.sessionPresent, nullptr, reply ? &reply->properties : nullptr);
    }

    static void ConnectFailed(void* context, MQTTAsync_failureData* reply) noexcept
    {
        static_cast<Impl*>(context)->PushLink(Link::ConnectFailed, reply ? reply->code : -1,
            false, reply ? reply->message : nullptr);
    }

    static void ConnectFailed5(void* context, MQTTAsync_failureData5* reply) noexcept
    {
        const int reason = reply && reply->reasonCode ? static_cast<int>(reply->reasonCode) : reply ? reply->code : -1;
        static_cast<Impl*>(context)->PushLink(Link::ConnectFailed, reason, false,
            reply ? reply->message : nullptr, reply ? &reply->properties : nullptr);
    }

    static void Lost(void* context, char* cause) noexcept
    {
        static_cast<Impl*>(context)->PushLink(Link::Lost, -1, false, cause);
    }

    static void BrokerDisconnected(void* context, MQTTProperties* properties, MQTTReasonCodes reason) noexcept
    {
        static_cast<Impl*>(context)->PushLink(Link::Lost, reason, false, nullptr, properties);
    }

    static int TlsError(const char* text, size_t size, void* context) noexcept
    {
        auto& self = *static_cast<Impl*>(context);
        try
        {
            std::lock_guard lock(self.mutex);
            self.tlsDiagnostic.append(text, std::min(size, 2048 - self.tlsDiagnostic.size()));
        }
        catch(...) {}
        return 1;
    }

    static void Closed(void* context, MQTTAsync_successData*) noexcept
    {
        static_cast<Impl*>(context)->PushLink(Link::Closed, 0, false, nullptr);
    }

    static void Closed5(void* context, MQTTAsync_successData5*) noexcept
    {
        Closed(context, nullptr);
    }

    static int Arrived(void* context, char* topic, int topicLength, MQTTAsync_message* message) noexcept
    {
        auto& self = *static_cast<Impl*>(context);
        self.rx.fetch_add(1, std::memory_order_relaxed);
        try
        {
            Event event;
            event.kind = EventKind::Received;
            event.topic = topicLength > 0 ? std::string(topic, static_cast<std::size_t>(topicLength)) : std::string(topic);
            event.payloadSize = static_cast<std::size_t>(message->payloadlen);
            const auto copy = std::min(event.payloadSize, static_cast<std::size_t>(self.profile.maximumPacketBytes));
            if(copy)
                event.payload.assign(static_cast<const char*>(message->payload), copy);
            event.qos = message->qos;
            event.retain = message->retained != 0;
            event.duplicate = message->dup != 0;
            event.properties = DisplayProperties(message->properties);
            if(const auto* correlation = MQTTProperties_getProperty(&message->properties, MQTTPROPERTY_CODE_CORRELATION_DATA))
                event.correlationHex = EncodeHex(CopyString(correlation->value.data));
            const auto size = EventBytes(event);
            {
                std::lock_guard lock(self.mutex);
                if(self.received.size() < 2048 && self.receivedBytes + size <= MailboxBytes)
                {
                    self.received.push_back(std::move(event));
                    self.receivedBytes += size;
                }
                else
                    self.dropped.fetch_add(1, std::memory_order_relaxed);
            }
        }
        catch(...)
        {
            self.dropped.fetch_add(1, std::memory_order_relaxed);
        }
        MQTTAsync_freeMessage(&message);
        MQTTAsync_free(topic);
        return 1;
    }

    void EnsureHandle()
    {
        if(handle)
            return;
        MQTTAsync_createOptions options = MQTTAsync_createOptions_initializer;
        options.MQTTVersion = profile.mqtt5 ? MQTTVERSION_5 : MQTTVERSION_3_1_1;
        Check(MQTTAsync_createWithOptions(&handle, WireUri(profile.uri).c_str(), profile.clientId.c_str(),
            MQTTCLIENT_PERSISTENCE_NONE, nullptr, &options));
        try
        {
            Check(MQTTAsync_setCallbacks(handle, this, &Lost, &Arrived, nullptr));
            if(profile.mqtt5)
                Check(MQTTAsync_setDisconnected(handle, this, &BrokerDisconnected));
        }
        catch(...)
        {
            MQTTAsync_destroy(&handle);
            throw;
        }
    }

    void BeginConnect()
    {
        try
        {
            EnsureHandle();
            MQTTAsync_connectOptions options = profile.mqtt5
                ? MQTTAsync_connectOptions MQTTAsync_connectOptions_initializer5
                : MQTTAsync_connectOptions MQTTAsync_connectOptions_initializer;
            options.context = this;
            options.MQTTVersion = profile.mqtt5 ? MQTTVERSION_5 : MQTTVERSION_3_1_1;
            options.cleansession = !profile.mqtt5 && profile.cleanStart;
            options.cleanstart = profile.mqtt5 && profile.cleanStart && (!reconnecting || profile.sessionExpiry == 0);
            options.keepAliveInterval = profile.keepAlive;
            options.connectTimeout = profile.connectTimeout;
            options.maxInflight = static_cast<int>(Outstanding);
            options.username = profile.username.empty() ? nullptr : profile.username.c_str();
            options.binarypwd.len = static_cast<int>(secrets.password.size());
            options.binarypwd.data = secrets.password.empty() ? nullptr : secrets.password.data();
            options.onSuccess = profile.mqtt5 ? nullptr : &Connected;
            options.onFailure = profile.mqtt5 ? nullptr : &ConnectFailed;
            options.onSuccess5 = profile.mqtt5 ? &Connected5 : nullptr;
            options.onFailure5 = profile.mqtt5 ? &ConnectFailed5 : nullptr;
            if(!proxyConfigured)
            {
                options.httpProxy = profile.proxy.empty() ? nullptr : profile.proxy.c_str();
                options.httpsProxy = profile.secureProxy.empty() ? nullptr : profile.secureProxy.c_str();
            }
            if(!headers.empty())
                options.httpHeaders = headers.data();

            MQTTAsync_SSLOptions tls = MQTTAsync_SSLOptions_initializer;
            if(profile.uri.starts_with("ssl://") || profile.uri.starts_with("mqtts://") || profile.uri.starts_with("wss://"))
            {
                tls.verify = 1;
                tls.enableServerCertAuth = 1;
                tls.trustStore = profile.caFile.empty() ? nullptr : profile.caFile.c_str();
                tls.keyStore = profile.clientCertificate.empty() ? nullptr : profile.clientCertificate.c_str();
                tls.privateKey = profile.clientKey.empty() ? nullptr : profile.clientKey.c_str();
                tls.privateKeyPassword = secrets.keyPassword.empty() ? nullptr : secrets.keyPassword.c_str();
                tls.ssl_error_cb = &TlsError;
                tls.ssl_error_context = this;
                options.ssl = &tls;
            }

            MQTTAsync_willOptions will = MQTTAsync_willOptions_initializer;
            Properties willProperties;
            if(profile.willEnabled)
            {
                will.topicName = profile.will.topic.c_str();
                will.qos = profile.will.qos;
                will.retained = profile.will.retain;
                will.payload.len = static_cast<int>(profile.will.payload.size());
                will.payload.data = profile.will.payload.empty() ? nullptr : profile.will.payload.data();
                options.will = &will;
                if(profile.mqtt5)
                {
                    willProperties.Message(profile.will);
                    if(profile.willDelay > 0)
                        willProperties.Number(MQTTPROPERTY_CODE_WILL_DELAY_INTERVAL, static_cast<uint32_t>(profile.willDelay));
                    options.willProperties = &willProperties.values;
                }
            }

            Properties connectProperties;
            if(profile.mqtt5)
            {
                connectProperties.Number(MQTTPROPERTY_CODE_SESSION_EXPIRY_INTERVAL, static_cast<uint32_t>(profile.sessionExpiry));
                connectProperties.Number(MQTTPROPERTY_CODE_RECEIVE_MAXIMUM, static_cast<uint32_t>(profile.receiveMaximum));
                connectProperties.Number(MQTTPROPERTY_CODE_MAXIMUM_PACKET_SIZE, static_cast<uint32_t>(profile.maximumPacketBytes));
                connectProperties.User(profile.connectProperties);
                options.connectProperties = &connectProperties.values;
            }
            state = State::Connecting;
            const int result = MQTTAsync_connect(handle, &options);
            proxyConfigured = true;
            Check(result);
        }
        catch(const std::exception& error)
        {
            AddLink(Link::ConnectFailed, Event{.result = error.what()});
        }
    }

    void AddLink(Link type, Event event)
    {
        if(type == Link::Closed)
        {
            state = State::Offline;
            event.result = "Disconnected";
        }
        else if(type == Link::Connected && requested)
        {
            state = State::Online;
            reconnecting = true;
            delay = profile.reconnectMin;
            attempted.clear();
            if(!event.sessionPresent)
            {
                ++generation;
                confirmed.clear();
            }
            event.result = event.sessionPresent ? "Connected, session resumed" : "Connected, new session";
        }
        else if(type == Link::Lost || type == Link::ConnectFailed)
        {
            if(requested && profile.reconnect && !PermanentRejection(event.reason, profile.mqtt5))
            {
                retryAt = Clock::now() + std::chrono::seconds(delay);
                delay = std::min(delay * 2, profile.reconnectMax);
                state = State::Retrying;
            }
            else if(requested)
                state = State::Error;
            else if(state != State::Disconnecting)
                state = State::Offline;

            if(event.result.empty())
            {
                if(event.reason > 0 && profile.mqtt5)
                    event.result = ReasonText(event.reason);
                else if(event.reason > 0)
                    event.result = "Broker rejected the connection";
                else if(type == Link::ConnectFailed)
                    event.result = ErrorText(event.reason);
                else
                    event.result = "Connection lost";
            }
            if(state == State::Retrying)
                event.result += "; reconnect scheduled";
        }
        outgoing.push_back(std::move(event));
    }

    void Connect()
    {
        if(state == State::Online || state == State::Connecting || state == State::Disconnecting)
            return;
        requested = true;
        reconnecting = false;
        delay = profile.reconnectMin;
        BeginConnect();
    }

    void Disconnect()
    {
        requested = false;
        for(const auto& entry : queue)
            PublishEvent(entry.message, entry.requestId, "Cancelled while offline", false);
        queue.clear();
        queueBytes = 0;
        if(state == State::Disconnecting)
            return;
        if(handle && MQTTAsync_isConnected(handle))
        {
            MQTTAsync_disconnectOptions options = profile.mqtt5
                ? MQTTAsync_disconnectOptions MQTTAsync_disconnectOptions_initializer5
                : MQTTAsync_disconnectOptions MQTTAsync_disconnectOptions_initializer;
            options.timeout = 300;
            options.context = this;
            options.onSuccess = profile.mqtt5 ? nullptr : &Closed;
            options.onSuccess5 = profile.mqtt5 ? &Closed5 : nullptr;
            if(MQTTAsync_disconnect(handle, &options) == MQTTASYNC_SUCCESS)
            {
                state = State::Disconnecting;
                closeAt = Clock::now() + 1500ms;
                return;
            }
        }
        if(state != State::Offline)
            CloseHandle();
    }

    void CloseHandle()
    {
        if(handle)
            MQTTAsync_destroy(&handle);
        proxyConfigured = false;
        for(const auto& pending : operations)
        {
            if(pending->ready.load(std::memory_order_acquire))
            {
                Complete(*pending);
                continue;
            }
            Event event = pending->event;
            event.result = "Cancelled on disconnect";
            outgoing.push_back(std::move(event));
        }
        operations.clear();
        inFlightBytes = 0;
        {
            std::lock_guard lock(mutex);
            links.clear();
        }
        AddLink(Link::Closed, {});
    }

    MQTTAsync_responseOptions Response(Pending& pending) const
    {
        MQTTAsync_responseOptions response = MQTTAsync_responseOptions_initializer;
        response.context = &pending;
        response.onSuccess = profile.mqtt5 ? nullptr : &Pending::Success;
        response.onFailure = profile.mqtt5 ? nullptr : &Pending::Failure;
        response.onSuccess5 = profile.mqtt5 ? &Pending::Success5 : nullptr;
        response.onFailure5 = profile.mqtt5 ? &Pending::Failure5 : nullptr;
        return response;
    }

    void PublishEvent(const Publish& message, const std::string& requestId, std::string result, bool withPayload)
    {
        Event event;
        event.kind = EventKind::Published;
        event.topic = message.topic;
        event.qos = message.qos;
        event.retain = message.retain;
        event.payloadSize = message.payload.size();
        if(withPayload)
            event.payload = message.payload;
        event.requestId = requestId;
        event.result = std::move(result);
        outgoing.push_back(std::move(event));
    }

    void Submit(const Publish& message, const std::string& requestId)
    {
        const auto bytes = PublishBytes(message);
        if(!CanSubmit(bytes))
            throw std::runtime_error("The MQTT in-flight limit was reached.");
        Properties properties;
        if(profile.mqtt5)
            properties.Message(message);
        auto pending = std::make_unique<Pending>();
        pending->operation = Operation::Publish;
        pending->bytes = bytes;
        pending->event.kind = EventKind::Published;
        pending->event.topic = message.topic;
        pending->event.payloadSize = message.payload.size();
        pending->event.qos = message.qos;
        pending->event.retain = message.retain;
        pending->event.requestId = requestId;
        auto response = Response(*pending);
        MQTTAsync_message outgoingMessage = MQTTAsync_message_initializer;
        outgoingMessage.payload = const_cast<char*>(message.payload.data());
        outgoingMessage.payloadlen = static_cast<int>(message.payload.size());
        outgoingMessage.qos = message.qos;
        outgoingMessage.retained = message.retain;
        outgoingMessage.properties = properties.values;

        const auto submittedAt = std::chrono::system_clock::now();
        operations.push_back(std::move(pending));
        const int result = MQTTAsync_sendMessage(handle, message.topic.c_str(), &outgoingMessage, &response);
        if(result != MQTTASYNC_SUCCESS)
        {
            operations.pop_back();
            Check(result);
        }
        inFlightBytes += bytes;
        ++tx;
        PublishEvent(message, requestId, "Submitted", true);
        outgoing.back().timestamp = submittedAt;
        if(profile.mqtt5)
            outgoing.back().properties = DisplayProperties(properties.values);
    }

    bool CanSubmit(std::size_t bytes) const
    {
        return operations.size() < Outstanding && inFlightBytes + bytes <= QueueBytes;
    }

    std::string Send(Publish message)
    {
        Validate(message, profile.mqtt5);
        const auto requestId = std::to_string(++sequence);
        if(state == State::Online && MQTTAsync_isConnected(handle))
            Submit(message, requestId);
        else
        {
            if(profile.queueMessages == 0 || state == State::Disconnecting)
                throw std::runtime_error("Connect to the broker or enable the offline publish queue.");
            const auto bytes = PublishBytes(message);
            if(queue.size() >= static_cast<std::size_t>(profile.queueMessages) || queueBytes + bytes > QueueBytes)
                throw std::runtime_error("The offline publish queue is full.");
            int64_t expiry = profile.queueExpiry;
            if(message.expiry >= 0)
                expiry = std::min(expiry, message.expiry);
            if(expiry == 0)
                throw std::runtime_error("This message expires before it can be queued.");
            PublishEvent(message, requestId, "Queued offline", false);
            queue.push_back({std::move(message), requestId, Clock::now() + std::chrono::seconds(expiry), bytes});
            queueBytes += bytes;
        }
        return requestId;
    }

    void Reconcile()
    {
        if(state != State::Online || !MQTTAsync_isConnected(handle))
            return;

        const auto apply = [&](const Subscription& sub, Operation operation)
        {
            if(operations.size() >= Outstanding || attempted.contains(sub.filter))
                return;
            if(std::ranges::any_of(operations, [&](const auto& pending)
                { return pending->operation != Operation::Publish && pending->subscription.filter == sub.filter; }))
                return;
            attempted.insert(sub.filter);

            auto pending = std::make_unique<Pending>();
            pending->operation = operation;
            pending->subscription = sub;
            pending->generation = generation;
            pending->event.kind = EventKind::Subscription;
            pending->event.topic = sub.filter;
            pending->event.qos = sub.qos;
            auto response = Response(*pending);
            Properties properties;
            if(profile.mqtt5 && operation == Operation::Subscribe)
            {
                response.subscribeOptions.noLocal = sub.noLocal;
                response.subscribeOptions.retainAsPublished = sub.retainAsPublished;
                response.subscribeOptions.retainHandling = static_cast<unsigned char>(sub.retainHandling);
                if(sub.subscriptionId > 0)
                    properties.Number(MQTTPROPERTY_CODE_SUBSCRIPTION_IDENTIFIER, static_cast<uint32_t>(sub.subscriptionId));
                response.properties = properties.values;
            }

            operations.push_back(std::move(pending));
            const int result = operation == Operation::Subscribe
                ? MQTTAsync_subscribe(handle, sub.filter.c_str(), sub.qos, &response)
                : MQTTAsync_unsubscribe(handle, sub.filter.c_str(), &response);
            if(result != MQTTASYNC_SUCCESS)
                operations.back()->Finish(false, result, nullptr, nullptr);
        };

        for(const auto& old : confirmed)
        {
            if(std::ranges::none_of(profile.subscriptions, [&](const Subscription& sub)
                { return sub.enabled && sub.filter == old.filter; }))
                apply(old, Operation::Unsubscribe);
        }
        for(const auto& sub : profile.subscriptions)
        {
            if(sub.enabled && std::ranges::none_of(confirmed,
                [&](const Subscription& installed) { return SameWireSubscription(sub, installed); }))
                apply(sub, Operation::Subscribe);
        }
    }

    void Complete(const Pending& operation)
    {
        auto event = operation.event;
        std::string action;
        if(operation.operation == Operation::Publish)
            action = event.qos == 0 ? "Sent (QoS 0)" : "Acknowledged";
        else
        {
            action = operation.operation == Operation::Subscribe ? "Subscribed" : "Unsubscribed";
            if(operation.success && operation.generation == generation)
            {
                std::erase_if(confirmed, [&](const Subscription& sub)
                    { return sub.filter == operation.subscription.filter; });
                if(operation.operation == Operation::Subscribe)
                    confirmed.push_back(operation.subscription);
            }
        }

        if(!operation.success)
        {
            const auto reason = event.reason < 0 ? ErrorText(event.reason)
                : profile.mqtt5 ? ReasonText(event.reason) : "Broker rejected the request";
            event.result = "Failed: " + (event.result.empty() ? reason : event.result);
        }
        else if(profile.mqtt5 && event.reason > 0)
            event.result = action + ": " + ReasonText(event.reason);
        else
            event.result = action;

        outgoing.push_back(std::move(event));
    }

    std::vector<Event> Poll()
    {
        std::deque<LinkEvent> newLinks;
        std::vector<Event> newMessages;
        {
            std::lock_guard lock(mutex);
            newLinks.swap(links);
            newMessages.swap(received);
            receivedBytes = 0;
        }
        std::erase_if(operations, [&](const auto& operation)
        {
            if(!operation->ready.load(std::memory_order_acquire))
                return false;
            Complete(*operation);
            inFlightBytes -= operation->bytes;
            return true;
        });


        for(auto& link : newLinks)
        {
            if(link.type == Link::Closed)
            {
                if(state == State::Disconnecting)
                    CloseHandle();
            }
            else
                AddLink(link.type, std::move(link.event));
        }

        const auto now = Clock::now();
        if(state == State::Disconnecting && now >= closeAt)
            CloseHandle();
        if(state == State::Retrying && now >= retryAt)
            BeginConnect();

        Reconcile();
        while(!queue.empty())
        {
            auto& entry = queue.front();
            if(now >= entry.expires)
                PublishEvent(entry.message, entry.requestId, "Expired while offline", false);
            else if(state == State::Online && MQTTAsync_isConnected(handle) && CanSubmit(entry.bytes))
            {
                try
                {
                    if(entry.message.expiry >= 0)
                        entry.message.expiry = std::chrono::ceil<std::chrono::seconds>(entry.expires - now).count();
                    Submit(entry.message, entry.requestId);
                }
                catch(const std::exception& error)
                {
                    PublishEvent(entry.message, entry.requestId, error.what(), false);
                }
            }
            else
                break;
            queueBytes -= entry.bytes;
            queue.pop_front();
        }
        // A later entry may have a shorter expiry than the head of the queue.
        std::erase_if(queue, [&](const Queued& entry)
        {
            if(now < entry.expires)
                return false;
            PublishEvent(entry.message, entry.requestId, "Expired while offline", false);
            queueBytes -= entry.bytes;
            return true;
        });

        auto result = std::exchange(outgoing, {});
        std::ranges::move(newMessages, std::back_inserter(result));
        std::ranges::stable_sort(result, {}, &Event::timestamp);
        return result;
    }

    Profile profile;
    Secrets secrets;
    std::vector<MQTTAsync_nameValue> headers;
    MQTTAsync handle = nullptr;
    bool proxyConfigured = false;
    State state = State::Offline;
    bool requested = false;
    bool reconnecting = false;
    unsigned int generation = 0;
    int delay;
    Clock::time_point retryAt;
    Clock::time_point closeAt;
    std::vector<Subscription> confirmed;
    std::set<std::string> attempted;
    std::vector<std::unique_ptr<Pending>> operations;
    std::size_t inFlightBytes = 0;
    std::vector<Event> outgoing;
    std::deque<Queued> queue;
    std::size_t queueBytes = 0;
    std::uint64_t sequence = 0;
    std::atomic<std::uint64_t> rx = 0;
    std::uint64_t tx = 0;
    std::atomic<std::uint64_t> dropped = 0;
    std::mutex mutex;
    std::deque<LinkEvent> links;
    std::string tlsDiagnostic;
    std::vector<Event> received;
    std::size_t receivedBytes = 0;
};

Client::Client(Profile profile, Secrets secrets)
    : m_impl(std::make_unique<Impl>(std::move(profile), std::move(secrets))) {}

Client::~Client() = default;

void Client::Connect() { m_impl->Connect(); }
void Client::Disconnect() { m_impl->Disconnect(); }

void Client::SetSubscriptions(std::vector<Subscription> subscriptions)
{
    auto& impl = *m_impl;
    if(subscriptions.size() > MaxSubscriptions)
        throw std::invalid_argument("Too many subscriptions in a profile.");
    std::set<std::string_view> filters;
    for(const auto& subscription : subscriptions)
    {
        Validate(subscription, impl.profile.mqtt5);
        if(!filters.insert(subscription.filter).second)
            throw std::invalid_argument("A topic filter is listed more than once.");
    }
    impl.profile.subscriptions = std::move(subscriptions);
    impl.attempted.clear();
}

std::string Client::Send(Publish message) { return m_impl->Send(std::move(message)); }
std::vector<Event> Client::Poll() { return m_impl->Poll(); }
State Client::GetState() const { return m_impl->state; }
const std::vector<Subscription>& Client::ConfirmedSubscriptions() const { return m_impl->confirmed; }

Counters Client::GetCounters() const
{
    return {
        m_impl->rx.load(std::memory_order_relaxed), m_impl->tx,
        m_impl->dropped.load(std::memory_order_relaxed), m_impl->queue.size()
    };
}
}
