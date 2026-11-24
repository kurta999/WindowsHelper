#include "pch.hpp"
#include "gui/MqttWorkspace.hpp"
#include "SettingsReader.hpp"

#include <wx/file.h>
#include <wx/filename.h>
#include <wx/secretstore.h>

#ifdef _WIN32
#include <wincred.h>
#endif

#include <thread>

namespace mqtt
{
namespace
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

wxString Wx(std::string_view text)
{
    return wxString::FromUTF8(text.data(), text.size());
}

#ifdef _WIN32
std::string Service(const std::string& id)
{
    return "WindowsHelper/MqttClient/" + id;
}
#endif

std::optional<Secrets> LoadCredentials(const std::string& id)
{
#ifdef _WIN32
    PCREDENTIALW entry = nullptr;
    if(!CredReadW(Wx(Service(id)).wc_str(), CRED_TYPE_GENERIC, 0, &entry))
    {
        if(GetLastError() == ERROR_NOT_FOUND)
            return std::nullopt;
        throw std::runtime_error("Windows Credential Manager could not read the MQTT credentials.");
    }
    const std::unique_ptr<CREDENTIALW, decltype(&CredFree)> owner(entry, &CredFree);
    const auto* data = reinterpret_cast<const char*>(entry->CredentialBlob);
    return ReadSecrets({data, entry->CredentialBlobSize});
#elif wxUSE_SECRETSTORE
    auto store = wxSecretStore::GetDefault();
    wxString user;
    wxSecretValue secret;
    if(store.IsOk() && store.Load(Wx(Service(id)), user, secret))
        return ReadSecrets({static_cast<const char*>(secret.GetData()), secret.GetSize()});
    return std::nullopt;
#else
    (void)id;
    return std::nullopt;
#endif
}

void StoreCredentials(const std::string& id, const std::optional<Secrets>& secret)
{
#ifdef _WIN32
    auto service = Wx(Service(id));
    if(!secret)
    {
        if(!CredDeleteW(service.wc_str(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND)
            throw std::runtime_error("Windows Credential Manager could not remove the MQTT credentials.");
        return;
    }
    auto bytes = WriteSecrets(*secret);
    if(bytes.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE)
        throw std::runtime_error("The credentials exceed the Windows Credential Manager size limit.");
    CREDENTIALW entry{};
    entry.Type = CRED_TYPE_GENERIC;
    entry.TargetName = const_cast<wchar_t*>(service.wc_str());
    entry.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
    entry.CredentialBlobSize = static_cast<DWORD>(bytes.size());
    entry.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if(!CredWriteW(&entry, 0))
        throw std::runtime_error("Windows Credential Manager could not save the MQTT credentials.");
#elif wxUSE_SECRETSTORE
    auto store = wxSecretStore::GetDefault();
    const auto service = Wx(Service(id));
    if(!secret)
    {
        if(store.IsOk() && LoadCredentials(id) && !store.Delete(service))
            throw std::runtime_error("The system secret store could not remove the MQTT credentials.");
        return;
    }
    const auto bytes = WriteSecrets(*secret);
    if(!store.IsOk() || !store.Save(service, "WindowsHelper", wxSecretValue(bytes.size(), bytes.data())))
        throw std::runtime_error("The system secret store could not save the MQTT credentials.");
#else
    (void)id;
    if(secret)
        throw std::runtime_error("This build has no system secret store. Clear Remember credentials to continue.");
#endif
}

std::string ReadFile(const wxString& path)
{
    wxFile file(path);
    const auto length = file.IsOpened() ? file.Length() : wxInvalidOffset;
    if(length == wxInvalidOffset || length > static_cast<wxFileOffset>(MaxWorkspaceBytes))
        throw std::runtime_error("Could not read the MQTT profile file or it exceeds 32 MiB.");
    std::string result(static_cast<std::size_t>(length), '\0');
    if(length != 0 && file.Read(result.data(), result.size()) != length)
        throw std::runtime_error("Could not read the complete MQTT profile file.");
    return result;
}

void WriteFile(const wxString& path, const std::string& bytes)
{
    wxTempFile file(path);
    if(!file.IsOpened() || !file.Write(bytes.data(), bytes.size()) || !file.Commit())
        throw std::runtime_error("Could not save the MQTT profile file.");
}

bool IsIdle(State state)
{
    return state == State::Offline || state == State::Error;
}
}

void Workspace::LoadSettings(SettingsReader& reader)
{
    const auto config = reader.OptionalSection(SettingsSection());
    m_configPath = config ? config->get<std::string>("ProfileFile", "mqtt-profiles.json") : "mqtt-profiles.json";
}

void Workspace::SaveSettings(std::ostream& out) const
{
    out << "[MqttClient]\nProfileFile = " << m_configPath << "\n\n";
}

void Workspace::Initialize()
{
    m_path = Wx(m_configPath);
    if(m_path.empty())
        m_path = "mqtt-profiles.json";
    wxFileName file(m_path);
    file.MakeAbsolute();
    m_path = file.GetFullPath();
    if(!wxFileExists(m_path))
        return;
    try
    {
        m_profiles = ReadWorkspace(ReadFile(m_path));
    }
    catch(const std::exception& error)
    {
        m_error = error.what();
        LOG(LogLevel::Error, "Cannot load the MQTT workspace: {}", m_error);
    }
}

void Workspace::Start()
{
    for(const auto& profile : m_profiles)
    {
        if(!profile.autoConnect)
            continue;
        try
        {
            Connect(profile.id);
        }
        catch(const std::exception& error)
        {
            Report(profile, error.what());
        }
    }
}

void Workspace::Stop()
{
    for(auto* clients : {&m_tests, &m_clients})
        for(auto& [id, client] : *clients)
            client->Disconnect();

    const auto deadline = Clock::now() + 750ms;
    bool closing = true;
    while(closing && Clock::now() < deadline)
    {
        closing = false;
        for(auto* clients : {&m_tests, &m_clients})
        {
            for(auto& [id, client] : *clients)
            {
                (void)client->Poll();
                closing |= client->GetState() == State::Disconnecting;
            }
        }
        if(closing)
            std::this_thread::sleep_for(10ms);
    }
    for(auto& profile : m_profiles)
    {
        if(auto client = m_clients.find(profile.id); client != m_clients.end() &&
            profile.confirmedSubscriptions != client->second->ConfirmedSubscriptions())
        {
            profile.confirmedSubscriptions = client->second->ConfirmedSubscriptions();
            m_dirty = true;
        }
    }
    m_tests.clear();
    m_clients.clear();
    if(m_dirty)
    {
        try
        {
            Save(m_profiles);
            m_dirty = false;
        }
        catch(const std::exception& error)
        {
            LOG(LogLevel::Error, "Cannot save MQTT session subscriptions: {}", error.what());
        }
    }
}

const Profile* Workspace::Find(const std::string& id) const
{
    const auto found = std::ranges::find(m_profiles, id, &Profile::id);
    return found == m_profiles.end() ? nullptr : &*found;
}

State Workspace::Status(const std::string& id) const
{
    const auto client = m_clients.find(id);
    return client == m_clients.end() ? State::Offline : client->second->GetState();
}

Counters Workspace::Statistics(const std::string& id) const
{
    const auto client = m_clients.find(id);
    return client == m_clients.end() ? Counters{} : client->second->GetCounters();
}

State Workspace::Status() const
{
    const auto active = [&](State state)
    {
        return std::ranges::any_of(m_clients, [&](const auto& link) { return link.second->GetState() == state; });
    };
    for(const auto state : {State::Online, State::Connecting, State::Retrying, State::Error, State::Disconnecting})
        if(active(state))
            return state;
    return State::Offline;
}

Secrets Workspace::Credentials(const std::string& id) const
{
    if(const auto found = m_credentials.find(id); found != m_credentials.end())
        return found->second;
    const auto* profile = Find(id);
    if(profile && profile->rememberSecrets)
        return LoadCredentials(id).value_or(Secrets{});
    return {};
}

void Workspace::Save(const std::vector<Profile>& profiles) const
{
    if(!m_error.empty())
        throw std::runtime_error("Repair or move the unreadable MQTT profile file and restart WindowsHelper.");
    WriteFile(m_path, WriteWorkspace(profiles));
}

void Workspace::SaveProfile(Profile profile, std::optional<Secrets> credentials)
{
    const auto* old = Find(profile.id);
    const bool connectionEdit = credentials.has_value();
    const bool subscriptionEdit = old && old->subscriptions != profile.subscriptions;
    if(connectionEdit && (!IsIdle(Status(profile.id)) || m_tests.contains(profile.id)))
        throw std::runtime_error("Disconnect this profile and wait for its connection test before editing it.");
    if(old && (old->uri != profile.uri || old->clientId != profile.clientId || old->mqtt5 != profile.mqtt5))
        profile.confirmedSubscriptions.clear();
    else if(old)
        profile.confirmedSubscriptions = old->confirmedSubscriptions;

    Validate(profile);
    if(credentials)
    {
        // Exercise the same validation the actual connection will use.
        Client validated(profile, *credentials);
    }
    auto updated = m_profiles;
    const auto entry = std::ranges::find(updated, profile.id, &Profile::id);
    if(entry == updated.end())
    {
        if(updated.size() >= MaxProfiles)
            throw std::runtime_error("The MQTT profile limit has been reached.");
        updated.push_back(profile);
    }
    else
        *entry = profile;

    const bool hadStored = connectionEdit && old && old->rememberSecrets;
    const auto oldCredentials = hadStored ? LoadCredentials(profile.id) : std::nullopt;
    if(credentials && (profile.rememberSecrets || hadStored))
        StoreCredentials(profile.id, profile.rememberSecrets ? credentials : std::nullopt);
    try
    {
        Save(updated);
    }
    catch(...)
    {
        if(credentials && (profile.rememberSecrets || hadStored))
        {
            try { StoreCredentials(profile.id, oldCredentials); }
            catch(const std::exception& error) { LOG(LogLevel::Error, "Cannot restore MQTT credentials: {}", error.what()); }
        }
        throw;
    }
    m_profiles = std::move(updated);
    m_dirty = false;
    if(credentials)
    {
        m_clients.erase(profile.id);
        m_credentials.insert_or_assign(profile.id, std::move(*credentials));
    }
    else if(const auto client = m_clients.find(profile.id); subscriptionEdit && client != m_clients.end())
        client->second->SetSubscriptions(std::move(profile.subscriptions));
}

void Workspace::Remove(const std::string& id)
{
    if(!IsIdle(Status(id)) || m_tests.contains(id))
        throw std::runtime_error("Disconnect this profile before removing it.");
    const auto* profile = Find(id);
    if(!profile)
        return;
    auto updated = m_profiles;
    std::erase_if(updated, [&](const Profile& item) { return item.id == id; });
    const auto credentials = profile->rememberSecrets ? LoadCredentials(id) : std::nullopt;
    if(credentials)
        StoreCredentials(id, std::nullopt);
    try { Save(updated); }
    catch(...)
    {
        if(credentials)
        {
            try { StoreCredentials(id, credentials); }
            catch(const std::exception& error) { LOG(LogLevel::Error, "Cannot restore MQTT credentials: {}", error.what()); }
        }
        throw;
    }
    m_profiles = std::move(updated);
    m_dirty = false;
    m_clients.erase(id);
    m_credentials.erase(id);
}

void Workspace::Import(const wxString& path)
{
    auto imported = ReadWorkspace(ReadFile(path));
    auto updated = m_profiles;
    if(updated.size() + imported.size() > MaxProfiles)
        throw std::runtime_error("Import would exceed the MQTT profile limit.");
    for(auto& item : imported)
    {
        item.id = NewId();
        item.confirmedSubscriptions.clear();
        item.rememberSecrets = false;
        item.autoConnect = false;
        updated.push_back(std::move(item));
    }
    Save(updated);
    m_profiles = std::move(updated);
    m_dirty = false;
}

void Workspace::Export(const wxString& path) const
{
    wxFileName destination(path);
    destination.MakeAbsolute();
    if(destination == wxFileName(m_path))
        throw std::runtime_error("Choose a destination other than the live MQTT workspace.");
    WriteFile(path, WriteWorkspace(m_profiles, true));
}

Client& Workspace::Ensure(const Profile& profile)
{
    if(const auto client = m_clients.find(profile.id); client != m_clients.end())
        return *client->second;
    auto client = std::make_unique<Client>(profile, Credentials(profile.id));
    return *m_clients.emplace(profile.id, std::move(client)).first->second;
}

void Workspace::Connect(const std::string& id)
{
    if(const auto* profile = Find(id))
    {
        for(const auto& other : m_profiles)
        {
            if(other.id != id && other.uri == profile->uri && other.clientId == profile->clientId &&
                !IsIdle(Status(other.id)))
                throw std::runtime_error("Another active profile uses this broker and client ID.");
        }
        Ensure(*profile).Connect();
    }
}

void Workspace::Disconnect(const std::string& id)
{
    if(const auto client = m_clients.find(id); client != m_clients.end())
        client->second->Disconnect();
}

void Workspace::Test(const std::string& id)
{
    if(m_tests.contains(id))
        throw std::runtime_error("A connection test is already in progress.");
    if(const auto* profile = Find(id))
    {
        auto probe = *profile;
        probe.clientId = "wh-test-" + NewId().substr(0, 14);
        probe.cleanStart = true;
        probe.sessionExpiry = 0;
        probe.reconnect = false;
        probe.willEnabled = false;
        probe.subscriptions.clear();
        probe.confirmedSubscriptions.clear();
        auto client = std::make_unique<Client>(std::move(probe), Credentials(id));
        client->Connect();
        m_tests.emplace(id, std::move(client));
    }
}

std::string Workspace::Send(const std::string& id, Publish publish)
{
    const auto* profile = Find(id);
    if(!profile)
        throw std::runtime_error("Select a broker profile.");
    return Ensure(*profile).Send(std::move(publish));
}

bool Workspace::Subscribed(const std::string& id, const std::string& filter) const
{
    const auto client = m_clients.find(id);
    return client != m_clients.end() && client->second->GetState() == State::Online &&
        std::ranges::find(client->second->ConfirmedSubscriptions(), filter, &Subscription::filter)
            != client->second->ConfirmedSubscriptions().end();
}

void Workspace::Report(const Profile& profile, std::string message)
{
    m_notices.push_back({profile.id, profile.name, Event{.result = std::move(message)}});
}

std::vector<Record> Workspace::Poll()
{
    auto result = std::exchange(m_notices, {});
    for(auto& profile : m_profiles)
    {
        if(const auto found = m_tests.find(profile.id); found != m_tests.end())
        {
            auto& client = *found->second;
            for(auto& event : client.Poll())
            {
                event.result = "Connection test: " + event.result;
                result.push_back({profile.id, profile.name, std::move(event)});
            }
            if(client.GetState() == State::Online)
                client.Disconnect();
            if(IsIdle(client.GetState()))
                m_tests.erase(found);
        }
        if(const auto found = m_clients.find(profile.id); found != m_clients.end())
        {
            auto& client = *found->second;
            for(auto& event : client.Poll())
                result.push_back({profile.id, profile.name, std::move(event)});
            if(profile.confirmedSubscriptions != client.ConfirmedSubscriptions())
            {
                profile.confirmedSubscriptions = client.ConfirmedSubscriptions();
                if(!m_dirty)
                    m_saveAt = Clock::now() + 1s;
                m_dirty = true;
            }
        }
    }
    if(m_dirty && Clock::now() >= m_saveAt)
    {
        try
        {
            Save(m_profiles);
            m_dirty = false;
        }
        catch(const std::exception& error)
        {
            LOG(LogLevel::Error, "Cannot save MQTT session subscriptions: {}", error.what());
            m_saveAt = Clock::now() + 30s;
        }
    }
    return result;
}
}
