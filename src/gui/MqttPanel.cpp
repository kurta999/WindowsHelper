#include "pch.hpp"
#include "gui/MqttPanel.hpp"
#include "gui/MqttWorkspace.hpp"

#include <nlohmann/json.hpp>

#include <wx/dcbuffer.h>
#include <wx/file.h>
#include <wx/listctrl.h>
#include <wx/splitter.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <deque>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string_view>

namespace mqtt
{
namespace
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Json = nlohmann::json;

wxString Wx(std::string_view text)
{
    return wxString::FromUTF8(text.data(), text.size());
}

std::string Utf8(const wxString& value)
{
    const auto bytes = value.ToUTF8();
    return bytes.length() ? std::string(bytes.data(), bytes.length()) : std::string{};
}

wxArrayString ChoiceLabels(std::initializer_list<wxString> labels)
{
    // Use the exported constructor so the prebuilt DLL owns the array construction.
    return wxArrayString(labels.size(), labels.begin());
}

const char* StateName(State state)
{
    switch(state)
    {
    case State::Connecting: return "Connecting";
    case State::Online: return "Connected";
    case State::Retrying: return "Reconnecting";
    case State::Disconnecting: return "Disconnecting";
    case State::Error: return "Connection failed";
    case State::Offline: return "Disconnected";
    }
    return "Disconnected";
}

const char* Direction(EventKind kind)
{
    switch(kind)
    {
    case EventKind::Connection: return "Connection";
    case EventKind::Received: return "RX";
    case EventKind::Published: return "TX";
    case EventKind::Subscription: return "Subscription";
    }
    return "";
}

wxString Timestamp(const Event& event, bool utc = false)
{
    const auto seconds = std::chrono::floor<std::chrono::seconds>(event.timestamp);
    const auto fraction = std::chrono::duration_cast<std::chrono::milliseconds>(event.timestamp - seconds).count();
    const wxDateTime date(std::chrono::system_clock::to_time_t(seconds));
    if(utc)
        return date.Format("%Y-%m-%dT%H:%M:%S", wxDateTime::UTC) + wxString::Format(".%03lldZ", fraction);
    return date.Format("%H:%M:%S") + wxString::Format(".%03lld", fraction);
}

wxString PayloadText(const Event& event, std::size_t limit, bool pretty = false)
{
    const std::string_view display(event.payload.data(), std::min(limit, event.payload.size()));
    wxString value;
    if(ValidUtf8(display))
    {
        value = Wx(display);
        if(pretty && display.size() == event.payloadSize)
        {
            try { value = Wx(JsonFormat(display)); }
            catch(const std::exception&) {}
        }
    }
    else
        value = "Hex\n" + Wx(EncodeHex(display));
    if(display.size() < event.payloadSize)
        value += wxString::Format("\n%zu of %zu bytes shown", display.size(), event.payloadSize);
    return value;
}

class Form final : public wxDialog
{
public:
    Form(wxWindow* parent, const wxString& title, int height = 580)
        : wxDialog(parent, wxID_ANY, title, wxDefaultPosition, wxSize(590, height),
            wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
    {
        auto* root = new wxBoxSizer(wxVERTICAL);
        m_grid = new wxPropertyGrid(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            wxPG_SPLITTER_AUTO_CENTER | wxPG_TOOLBAR);
        m_grid->SetExtraStyle(wxPG_EX_HELP_AS_TOOLTIPS);
        root->Add(m_grid, 1, wxEXPAND | wxALL, 8);
        root->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
        SetSizer(root);
        CentreOnParent();
    }

    void Category(const char* title) { m_grid->Append(new wxPropertyCategory(title)); }

    void Text(const char* name, const std::string& value, bool masked = false)
    {
        auto* property = m_grid->Append(new wxStringProperty(name, wxPG_LABEL, Wx(value)));
        if(masked)
            property->SetAttribute(wxPG_STRING_PASSWORD, true);
    }

    void File(const char* name, const std::string& value)
    {
        m_grid->Append(new wxFileProperty(name, wxPG_LABEL, Wx(value)));
    }

    void TextArea(const char* name, const std::string& value)
    {
        m_grid->Append(new wxLongStringProperty(name, wxPG_LABEL, Wx(value)));
    }

    void Integer(const char* name, long value)
    {
        m_grid->Append(new wxIntProperty(name, wxPG_LABEL, value));
    }

    void Choose(const char* name, std::initializer_list<wxString> options, int value)
    {
        m_grid->Append(new wxEnumProperty(name, wxPG_LABEL, ChoiceLabels(options), wxArrayInt{}, value));
    }

    void Flag(const char* name, bool value)
    {
        auto* property = m_grid->Append(new wxBoolProperty(name, wxPG_LABEL, value));
        property->SetAttribute(wxPG_BOOL_USE_CHECKBOX, true);
    }

    void Help(const char* name, const char* text) { m_grid->SetPropertyHelpString(name, text); }
    void Disable(const char* name) { m_grid->EnableProperty(name, false); }

    [[nodiscard]] std::string Get(const char* name) const
    {
        return Utf8(m_grid->GetPropertyValue(name).GetString());
    }

    [[nodiscard]] bool Enabled(const char* name) const { return m_grid->GetPropertyValueAsBool(name); }
    [[nodiscard]] int Number(const char* name) const
    {
        const long value = m_grid->GetPropertyValueAsLong(name);
        if(!std::in_range<int>(value))
            throw std::invalid_argument(std::string("The number is out of range for ") + name + ".");
        return static_cast<int>(value);
    }
    [[nodiscard]] int64_t WideNumber(const char* name) const
    {
        const auto text = Get(name);
        int64_t value = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if(error != std::errc{} || end != text.data() + text.size())
            throw std::invalid_argument(std::string("Enter an integer for ") + name + ".");
        return value;
    }

    bool Run(const std::function<void()>& save)
    {
        Bind(wxEVT_BUTTON, [this, &save](wxCommandEvent&)
        {
            if(!m_grid->CommitChangesFromEditor())
                return;
            try
            {
                save();
                EndModal(wxID_OK);
            }
            catch(const std::exception& error)
            {
                wxMessageBox(Wx(error.what()), "MQTT Client", wxOK | wxICON_ERROR, this);
            }
        }, wxID_OK);
        return ShowModal() == wxID_OK;
    }

private:
    wxPropertyGrid* m_grid = nullptr;
};

void AddPublishProperties(Form& form, const Publish& message)
{
    form.Text("Message expiry (s)", std::to_string(message.expiry));
    form.Help("Message expiry (s)", "Use -1 to omit the Message Expiry Interval.");
    form.Text("Content type", message.contentType);
    form.Text("Response topic", message.responseTopic);
    form.Text("Correlation data (hex)", message.correlationHex);
    form.Flag("UTF-8 payload indicator", message.utf8Payload);
    form.TextArea("User properties", FormatProperties(message.userProperties));
    form.Help("User properties", "Enter JSON pairs such as [[\"source\", \"WindowsHelper\"]].");
}

void ReadPublishProperties(Form& form, Publish& message)
{
    message.expiry = form.WideNumber("Message expiry (s)");
    message.contentType = form.Get("Content type");
    message.responseTopic = form.Get("Response topic");
    message.correlationHex = form.Get("Correlation data (hex)");
    message.utf8Payload = form.Enabled("UTF-8 payload indicator");
    message.userProperties = ParseProperties(form.Get("User properties"));
}

void EditProfile(wxWindow* parent, Workspace& workspace, Profile& profile, const Secrets& secrets)
{
    Form form(parent, "MQTT broker profile", 680);
    form.Category("Broker");
    form.Text("Profile name", profile.name);
    form.Text("Broker URI", profile.uri);
    form.Help("Broker URI", "Examples: tcp://localhost:1883, ssl://broker:8883, wss://broker:443/mqtt.");
    form.Text("Client ID", profile.clientId);
    form.Choose("Protocol", {"MQTT 3.1.1", "MQTT 5.0"}, profile.mqtt5 ? 1 : 0);
    form.Text("Username", profile.username);
    form.Text("Password", secrets.password, true);
    form.Flag("Remember credentials", profile.rememberSecrets);
    form.Flag("Connect at startup", profile.autoConnect);
    form.Category("Session and retry");
    form.Flag("Clean start / clean session", profile.cleanStart);
    form.Text("MQTT 5 session expiry (s)", std::to_string(profile.sessionExpiry));
    form.Integer("Keepalive (s)", profile.keepAlive);
    form.Integer("Connect timeout (s)", profile.connectTimeout);
    form.Flag("Reconnect automatically", profile.reconnect);
    form.Integer("First reconnect delay (s)", profile.reconnectMin);
    form.Integer("Maximum reconnect delay (s)", profile.reconnectMax);
    form.Integer("MQTT 5 receive maximum", profile.receiveMaximum);
    form.Integer("Maximum packet bytes", profile.maximumPacketBytes);
    form.TextArea("CONNECT user properties", FormatProperties(profile.connectProperties));
    form.Help("CONNECT user properties", "Enter JSON pairs such as [[\"source\", \"WindowsHelper\"]].");
    form.Category("TLS and WebSockets");
    form.File("Custom CA bundle (PEM)", profile.caFile);
    form.File("Client certificate (PEM)", profile.clientCertificate);
    form.File("Client private key (PEM)", profile.clientKey);
    form.Text("Private key password", secrets.keyPassword, true);
    form.Text("WebSocket HTTP proxy", profile.proxy);
    form.Text("WebSocket HTTPS proxy", profile.secureProxy);
    form.Text("WebSocket headers (JSON pairs)", FormatProperties(secrets.webSocketHeaders), true);
    form.Category("Last Will");
    form.Flag("Enable Last Will", profile.willEnabled);
    form.Text("Will topic", profile.will.topic);
    form.TextArea("Will payload (hex)", EncodeHex(profile.will.payload));
    form.Integer("Will QoS", profile.will.qos);
    form.Flag("Retain Will", profile.will.retain);
    form.Text("MQTT 5 Will delay (s)", std::to_string(profile.willDelay));
    AddPublishProperties(form, profile.will);
    form.Category("Offline publish queue");
    form.Integer("Maximum queued messages", profile.queueMessages);
    form.Help("Maximum queued messages", "Zero disables the queue. Messages are kept in memory.");
    form.Integer("Queued message lifetime (s)", profile.queueExpiry);
    (void)form.Run([&]
    {
        auto updated = profile;
        updated.name = form.Get("Profile name");
        updated.uri = form.Get("Broker URI");
        updated.clientId = form.Get("Client ID");
        updated.mqtt5 = form.Number("Protocol") == 1;
        updated.username = form.Get("Username");
        updated.rememberSecrets = form.Enabled("Remember credentials");
        updated.autoConnect = form.Enabled("Connect at startup");
        updated.cleanStart = form.Enabled("Clean start / clean session");
        updated.sessionExpiry = form.WideNumber("MQTT 5 session expiry (s)");
        updated.keepAlive = form.Number("Keepalive (s)");
        updated.connectTimeout = form.Number("Connect timeout (s)");
        updated.reconnect = form.Enabled("Reconnect automatically");
        updated.reconnectMin = form.Number("First reconnect delay (s)");
        updated.reconnectMax = form.Number("Maximum reconnect delay (s)");
        updated.receiveMaximum = form.Number("MQTT 5 receive maximum");
        updated.maximumPacketBytes = form.Number("Maximum packet bytes");
        updated.connectProperties = ParseProperties(form.Get("CONNECT user properties"));
        updated.caFile = form.Get("Custom CA bundle (PEM)");
        updated.clientCertificate = form.Get("Client certificate (PEM)");
        updated.clientKey = form.Get("Client private key (PEM)");
        updated.proxy = form.Get("WebSocket HTTP proxy");
        updated.secureProxy = form.Get("WebSocket HTTPS proxy");
        updated.willEnabled = form.Enabled("Enable Last Will");
        updated.will.topic = form.Get("Will topic");
        updated.will.payload = DecodeHex(form.Get("Will payload (hex)"), 65535);
        updated.will.qos = form.Number("Will QoS");
        updated.will.retain = form.Enabled("Retain Will");
        updated.willDelay = form.WideNumber("MQTT 5 Will delay (s)");
        ReadPublishProperties(form, updated.will);
        updated.queueMessages = form.Number("Maximum queued messages");
        updated.queueExpiry = form.Number("Queued message lifetime (s)");
        Secrets updatedSecrets{
            form.Get("Password"), form.Get("Private key password"),
            ParseProperties(form.Get("WebSocket headers (JSON pairs)"))
        };
        workspace.SaveProfile(updated, std::move(updatedSecrets));
        profile = std::move(updated);
    });
}

using RecordPtr = std::shared_ptr<const Record>;

class TrafficList final : public wxListCtrl
{
public:
    explicit TrafficList(wxWindow* parent) : wxListCtrl(parent, wxID_ANY, wxDefaultPosition,
        wxDefaultSize, wxLC_REPORT | wxLC_VIRTUAL | wxLC_SINGLE_SEL)
    {
        for(const auto& [label, width] : std::initializer_list<std::pair<const char*, int>>{
            {"Time", 100}, {"Profile", 115}, {"Direction", 100}, {"Topic / filter", 235},
            {"QoS", 48}, {"Bytes", 66}, {"Result", 250}})
            AppendColumn(label, wxLIST_FORMAT_LEFT, FromDIP(width));
    }

    wxString OnGetItemText(long row, long column) const override
    {
        if(row < 0 || static_cast<std::size_t>(row) >= rows.size())
            return {};
        const auto& record = *rows[static_cast<std::size_t>(row)];
        const auto& event = record.event;
        switch(column)
        {
        case 0: return Timestamp(event);
        case 1: return Wx(record.profileName);
        case 2: return Direction(event.kind);
        case 3: return Wx(event.topic);
        case 4: return event.qos < 0 ? wxString{} : wxString::Format("%d", event.qos);
        case 5:
            return event.kind == EventKind::Published || event.kind == EventKind::Received
                ? wxString::Format("%zu", event.payloadSize) : wxString{};
        case 6: return Wx(event.result);
        default: return {};
        }
    }

    [[nodiscard]] RecordPtr Selected() const
    {
        const auto selected = GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
        return selected >= 0 && static_cast<std::size_t>(selected) < rows.size()
            ? rows[static_cast<std::size_t>(selected)] : RecordPtr{};
    }

    void SetRows(std::vector<RecordPtr> entries, bool scroll)
    {
        const auto selected = Selected();
        if(selected)
            SetItemState(GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED), 0, wxLIST_STATE_SELECTED);
        rows = std::move(entries);
        SetItemCount(static_cast<long>(rows.size()));
        if(selected)
        {
            if(const auto item = std::ranges::find(rows, selected); item != rows.end())
                SetItemState(static_cast<long>(item - rows.begin()), wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
        }
        if(scroll && !rows.empty())
            EnsureVisible(static_cast<long>(rows.size() - 1));
        Refresh();
    }

private:
    std::vector<RecordPtr> rows;
};

class TopicData final : public wxTreeItemData
{
public:
    explicit TopicData(std::string value) : topic(std::move(value)) {}
    std::string topic;
};

class WatchPlot final : public wxPanel
{
public:
    explicit WatchPlot(wxWindow* parent) : wxPanel(parent, wxID_ANY)
    {
        SetMinSize(FromDIP(wxSize(200, 145)));
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { Paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& event) { Refresh(); event.Skip(); });
    }

    void SetSamples(const std::deque<std::pair<Clock::time_point, double>>& history)
    {
        m_samples = history;
        Refresh();
    }

private:
    void Paint()
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW)));
        dc.Clear();
        dc.SetTextForeground(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
        if(m_samples.empty())
        {
            dc.DrawText("Select a watch to view its numeric history.", FromDIP(10), FromDIP(10));
            return;
        }
        const auto [lo, hi] = std::ranges::minmax_element(m_samples, {}, [](const auto& sample) { return sample.second; });
        const double maximum = hi->second;
        const double minimum = lo->second;
        const auto maximumLabel = wxString::Format("%.6g", maximum);
        const auto minimumLabel = wxString::Format("%.6g", minimum);
        const int left = std::max(dc.GetTextExtent(maximumLabel).x, dc.GetTextExtent(minimumLabel).x) + FromDIP(12);
        const int top = FromDIP(12);
        const int width = GetClientSize().x - left - FromDIP(16);
        const int height = GetClientSize().y - top - FromDIP(26);
        if(width <= 0 || height <= 0)
            return;
        dc.DrawText(maximumLabel, FromDIP(4), top);
        if(minimum != maximum)
            dc.DrawText(minimumLabel, FromDIP(4), top + height - dc.GetCharHeight());
        dc.SetPen(wxPen(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT)));
        dc.DrawLine(left, top, left, top + height);
        dc.DrawLine(left, top + height, left + width, top + height);
        const double seconds = std::chrono::duration<double>(m_samples.back().first - m_samples.front().first).count();
        dc.DrawText(wxString::Format("%.1f s", seconds), left, top + height + FromDIP(4));
        dc.SetPen(wxPen(wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT), FromDIP(2)));
        const auto position = [&](const auto& sample)
        {
            const double elapsed = std::chrono::duration<double>(sample.first - m_samples.front().first).count();
            const double scale = std::max(std::abs(minimum), std::abs(maximum));
            const double ratio = minimum == maximum ? 0.5
                : (sample.second / scale - minimum / scale) / (maximum / scale - minimum / scale);
            return wxPoint(left + static_cast<int>(width * (seconds > 0 ? elapsed / seconds : 0.5)),
                top + height - static_cast<int>(height * ratio));
        };
        auto previous = position(m_samples.front());
        dc.DrawCircle(previous, FromDIP(2));
        for(const auto& sample : m_samples)
        {
            const auto point = position(sample);
            dc.DrawLine(previous, point);
            previous = point;
        }
    }

    std::deque<std::pair<Clock::time_point, double>> m_samples;
};

wxListCtrl* List(wxWindow* parent, std::initializer_list<std::pair<const char*, int>> columns)
{
    auto* list = new wxListCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxLC_REPORT | wxLC_SINGLE_SEL);
    for(const auto& [name, width] : columns)
        list->AppendColumn(name, wxLIST_FORMAT_LEFT, list->FromDIP(width));
    return list;
}

long Selection(wxListCtrl* list)
{
    return list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
}

std::string Csv(std::string text)
{
    const auto first = text.find_first_not_of(" \t\r\n");
    if(first != text.npos && std::string_view("=+-@").contains(text[first]))
        text.insert(text.begin(), '\'');
    std::string escaped = "\"";
    for(const char value : text)
    {
        if(value == '"')
            escaped += '"';
        escaped += value;
    }
    return escaped + '"';
}

std::string ExportRow(const Record& record, bool json)
{
    const auto& e = record.event;
    const auto time = Utf8(Timestamp(e, true));
    const auto hex = EncodeHex(e.payload);
    if(json)
    {
        return Json{
            {"time", time}, {"profileId", record.profileId}, {"profile", record.profileName},
            {"direction", Direction(e.kind)}, {"topic", e.topic}, {"qos", e.qos}, {"payloadBytes", e.payloadSize},
            {"payloadHex", hex}, {"retain", e.retain}, {"duplicate", e.duplicate}, {"reasonCode", e.reason},
            {"result", e.result}, {"requestId", e.requestId}, {"sessionPresent", e.sessionPresent},
            {"properties", e.properties.empty() ? Json::array() : Json::parse(e.properties)}
        }.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
    }
    return Csv(time) + ',' + Csv(record.profileName) + ',' + Csv(Direction(e.kind)) + ',' + Csv(e.topic)
        + ',' + std::to_string(e.qos) + ',' + std::to_string(e.payloadSize) + ',' + Csv(hex)
        + ',' + std::to_string(e.retain) + ',' + std::to_string(e.duplicate) + ',' + std::to_string(e.reason)
        + ',' + Csv(e.result) + ',' + Csv(e.requestId) + ',' + Csv(e.properties) + "\r\n";
}
}

struct Panel::Impl
{
    struct Series
    {
        std::string profile;
        Publish message;
        int remaining = 0;
        std::chrono::milliseconds interval{};
        Clock::time_point next;
    };

    struct Request
    {
        std::string profile;
        Publish message;
        Clock::time_point deadline;
        bool sent = false;
    };

    struct WatchSample
    {
        wxString value;
        wxString timestamp;
        Clock::time_point updated;
        std::deque<std::pair<Clock::time_point, double>> history;
    };

    struct Buffer
    {
        std::deque<RecordPtr> entries;
        std::size_t bytes = 0;
        std::size_t removed = 0;

        [[nodiscard]] static std::size_t Size(const Record& record)
        {
            const auto& e = record.event;
            return sizeof(Record) + record.profileName.size() + record.profileId.size() + e.topic.size()
                + e.payload.size() + e.result.size() + e.properties.size() + e.correlationHex.size();
        }

        void Add(const RecordPtr& record)
        {
            bytes += Size(*record);
            entries.push_back(record);
            while(entries.size() > 4000 || bytes > 24 * 1024 * 1024)
            {
                bytes -= Size(*entries.front());
                entries.pop_front();
                ++removed;
            }
        }
    };

    Impl(Panel& panel, Workspace& service) : owner(panel), workspace(service)
    {
        auto* root = new wxBoxSizer(wxVERTICAL);
        auto* bar = new wxBoxSizer(wxHORIZONTAL);
        profileChoice = new wxChoice(&owner, wxID_ANY);
        profileChoice->SetMinSize(owner.FromDIP(wxSize(155, -1)));
        profileChoice->Bind(wxEVT_CHOICE, [this](wxCommandEvent&)
        {
            const int selection = profileChoice->GetSelection();
            if(selection != wxNOT_FOUND)
                Activate(workspace.Profiles()[static_cast<std::size_t>(selection)].id);
        });
        bar->Add(profileChoice, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        connectButton = Button(&owner, bar, "Connect", [this] { workspace.Connect(active); });
        disconnectButton = Button(&owner, bar, "Disconnect", [this]
        {
            workspace.Disconnect(active);
            if(series && series->profile == active)
                series.reset();
            if(request && request->profile == active)
                request.reset();
        });
        status = new wxStaticText(&owner, wxID_ANY, "Disconnected");
        counters = new wxStaticText(&owner, wxID_ANY, wxEmptyString);
        bar->Add(status, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        bar->AddStretchSpacer();
        bar->Add(counters, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 6);
        root->Add(bar, 0, wxEXPAND | wxALL, 8);

        tabs = new wxAuiNotebook(&owner, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            wxAUI_NB_TOP | wxAUI_NB_SCROLL_BUTTONS);
        BuildConnections();
        BuildSubscriptions();
        BuildPublish();
        BuildLog();
        BuildWatch();
        root->Add(tabs, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
        notice = new wxStaticText(&owner, wxID_ANY, "Create a broker profile to get started.");
        notice->SetMinSize(owner.FromDIP(wxSize(100, -1)));
        root->Add(notice, 0, wxEXPAND | wxALL, 8);
        owner.SetSizer(root);
        RefreshProfiles();
        if(!workspace.LoadError().empty())
            SetNotice("Profile file could not be loaded. " + Wx(workspace.LoadError()));
    }

    wxButton* Button(wxWindow* parent, wxSizer* row, const wxString& label, std::function<void()> run)
    {
        auto* button = new wxButton(parent, wxID_ANY, label);
        button->Bind(wxEVT_BUTTON, [this, run = std::move(run)](wxCommandEvent&)
        {
            try { run(); }
            catch(const std::exception& error) { ShowError(error.what()); }
        });
        row->Add(button, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);
        return button;
    }

    void SetNotice(const wxString& value)
    {
        wxString line = value;
        line.Replace("\n", " ");
        if(line.length() > 260)
            line = line.Left(257) + "...";
        notice->SetLabel(line);
        notice->SetToolTip(value);
    }

    void ShowError(std::string_view message)
    {
        SetNotice(Wx(message));
        wxMessageBox(Wx(message), "MQTT Client", wxOK | wxICON_ERROR, &owner);
    }

    [[nodiscard]] const Profile& Current() const
    {
        const auto* profile = workspace.Find(active);
        if(!profile)
            throw std::runtime_error("Create or select a broker profile first.");
        return *profile;
    }

    wxPanel* Tab(const char* label, wxBoxSizer*& root)
    {
        auto* page = new wxPanel(tabs);
        root = new wxBoxSizer(wxVERTICAL);
        page->SetSizer(root);
        tabs->AddPage(page, label);
        return page;
    }

    void BuildConnections()
    {
        wxBoxSizer* root = nullptr;
        auto* page = Tab("Connections", root);
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        Button(page, row, "New profile", [this]
        {
            Profile profile;
            profile.id = NewId();
            profile.clientId = "wh-" + profile.id.substr(0, 20);
            profile.name = "Broker " + std::to_string(workspace.Profiles().size() + 1);
            EditProfile(&owner, workspace, profile, {});
            if(workspace.Find(profile.id))
                RefreshProfiles(profile.id);
        });
        const auto edit = [this]
        {
            auto profile = Current();
            if(const auto state = workspace.Status(active); state != State::Offline && state != State::Error)
                throw std::runtime_error("Disconnect the profile before editing its connection.");
            EditProfile(&owner, workspace, profile, workspace.Credentials(active));
            RefreshProfiles(profile.id);
        };
        Button(page, row, "Edit", edit);
        Button(page, row, "Duplicate", [this]
        {
            auto profile = Current();
            profile.id = NewId();
            profile.name += " (copy)";
            profile.clientId = "wh-" + profile.id.substr(0, 20);
            profile.rememberSecrets = false;
            profile.autoConnect = false;
            profile.confirmedSubscriptions.clear();
            EditProfile(&owner, workspace, profile, {});
            if(workspace.Find(profile.id))
                RefreshProfiles(profile.id);
        });
        Button(page, row, "Test connection", [this]
        {
            workspace.Test(Current().id);
            SetNotice("Testing with a temporary client ID. See the Log tab for broker details.");
        });
        Button(page, row, "Delete", [this]
        {
            const auto& profile = Current();
            if(wxMessageBox("Delete profile " + Wx(profile.name) + "?", "MQTT Client",
                wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, &owner) == wxYES)
            {
                workspace.Remove(profile.id);
                RefreshProfiles();
            }
        });
        row->AddStretchSpacer();
        Button(page, row, "Import", [this]
        {
            wxFileDialog chooser(&owner, "Import MQTT profiles", {}, {}, "JSON files (*.json)|*.json",
                wxFD_OPEN | wxFD_FILE_MUST_EXIST);
            if(chooser.ShowModal() == wxID_OK)
            {
                workspace.Import(chooser.GetPath());
                RefreshProfiles();
                SetNotice("Imported profiles. Set any broker credentials before connecting.");
            }
        });
        Button(page, row, "Export", [this]
        {
            wxFileDialog chooser(&owner, "Export MQTT profiles", {}, "mqtt-profiles.json",
                "JSON files (*.json)|*.json", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
            if(chooser.ShowModal() == wxID_OK)
            {
                workspace.Export(chooser.GetPath());
                SetNotice("Exported MQTT profiles without stored credentials.");
            }
        });
        root->Add(row, 0, wxEXPAND | wxALL, 8);
        connections = List(page, {{"Profile", 155}, {"Broker URI", 285}, {"Protocol", 100},
            {"Client ID", 205}, {"State", 130}, {"Auto-connect", 100}});
        connections->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& event)
        {
            const auto index = static_cast<std::size_t>(event.GetIndex());
            if(!switching && index < workspace.Profiles().size())
                Activate(workspace.Profiles()[index].id);
        });
        connections->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this, edit](wxListEvent&)
        {
            try { edit(); }
            catch(const std::exception& error) { ShowError(error.what()); }
        });
        root->Add(connections, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    }

    void BuildSubscriptions()
    {
        wxBoxSizer* root = nullptr;
        auto* page = Tab("Subscriptions", root);
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        Button(page, row, "Add filter", [this] { EditSubscription(-1); });
        Button(page, row, "Edit", [this] { EditSubscription(Selection(subscriptions)); });
        Button(page, row, "Toggle", [this]
        {
            auto profile = Current();
            if(const auto selected = Selection(subscriptions); selected >= 0)
            {
                auto& sub = profile.subscriptions.at(static_cast<std::size_t>(selected));
                sub.enabled = !sub.enabled;
                workspace.SaveProfile(std::move(profile));
                RefreshSubscriptions(selected);
            }
        });
        Button(page, row, "Remove", [this]
        {
            auto profile = Current();
            if(const auto selected = Selection(subscriptions); selected >= 0)
            {
                profile.subscriptions.erase(profile.subscriptions.begin() + selected);
                workspace.SaveProfile(std::move(profile));
                RefreshSubscriptions();
            }
        });
        Button(page, row, "Enable group", [this] { SetGroup(true); });
        Button(page, row, "Disable group", [this] { SetGroup(false); });
        root->Add(row, 0, wxEXPAND | wxALL, 8);
        subscriptions = List(page, {{"Topic filter", 250}, {"Group", 130}, {"QoS", 48}, {"Enabled", 75}, {"Broker", 260}});
        subscriptions->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& event)
        {
            try { EditSubscription(event.GetIndex()); }
            catch(const std::exception& error) { ShowError(error.what()); }
        });
        root->Add(subscriptions, 1, wxEXPAND | wxLEFT | wxRIGHT, 8);
        auto* details = new wxSplitterWindow(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
        details->SetMinimumPaneSize(owner.FromDIP(110));
        details->SetSashGravity(0.32);
        topics = new wxTreeCtrl(details, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            wxTR_DEFAULT_STYLE | wxTR_HIDE_ROOT | wxTR_SINGLE);
        topics->Bind(wxEVT_TREE_SEL_CHANGED, [this](wxTreeEvent&) { ShowTopic(); });
        topicDetails = new wxTextCtrl(details, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize,
            wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP);
        details->SplitVertically(topics, topicDetails, owner.FromDIP(235));
        root->Add(details, 1, wxEXPAND | wxALL, 8);
        auto* actions = new wxBoxSizer(wxHORIZONTAL);
        Button(page, actions, "Subscribe to topic", [this]
        {
            const auto topic = SelectedTopic();
            if(!topic.empty())
                EditSubscription(-1, topic);
        });
        Button(page, actions, "Publish to topic", [this]
        {
            const auto topic = SelectedTopic();
            if(!topic.empty())
            {
                publishTopic->ChangeValue(Wx(topic));
                tabs->SetSelection(2);
                payload->SetFocus();
            }
        });
        Button(page, actions, "Watch topic", [this]
        {
            const auto topic = SelectedTopic();
            if(!topic.empty())
            {
                EditWatch(-1, topic);
                tabs->SetSelection(4);
            }
        });
        root->Add(actions, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    }

    void BuildPublish()
    {
        wxBoxSizer* root = nullptr;
        auto* page = Tab("Publish", root);
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(page, wxID_ANY, "Topic"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        publishTopic = new wxTextCtrl(page, wxID_ANY);
        row->Add(publishTopic, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        row->Add(new wxStaticText(page, wxID_ANY, "QoS"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
        publishQos = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, ChoiceLabels({"0", "1", "2"}));
        publishQos->SetSelection(0);
        row->Add(publishQos, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        retain = new wxCheckBox(page, wxID_ANY, "Retain");
        row->Add(retain, 0, wxALIGN_CENTER_VERTICAL);
        root->Add(row, 0, wxEXPAND | wxALL, 8);

        row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(page, wxID_ANY, "Payload"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        encoding = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, ChoiceLabels({"UTF-8", "JSON", "Hex"}));
        encoding->SetSelection(0);
        row->Add(encoding, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        Button(page, row, "Load file", [this] { LoadPayload(); });
        Button(page, row, "Format JSON", [this]
        {
            payload->ChangeValue(Wx(JsonFormat(Utf8(payload->GetValue()))));
            encoding->SetSelection(1);
        });
        propertiesButton = Button(page, row, "MQTT 5 properties", [this]
        {
            Form form(&owner, "MQTT 5 publish properties", 430);
            AddPublishProperties(form, publishProperties);
            (void)form.Run([&]
            {
                auto updated = publishProperties;
                ReadPublishProperties(form, updated);
                updated.topic = "validation";
                mqtt::Validate(updated, true);
                publishProperties = std::move(updated);
            });
        });
        requestPreset = Button(page, row, "Request preset", [this]
        {
            publishProperties.responseTopic = "windowshelper/reply/" + Current().id;
            publishProperties.correlationHex = NewId();
            SetNotice("Reply topic and correlation data are set in MQTT 5 properties.");
        });
        root->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
        payload = new wxTextCtrl(page, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE | wxTE_DONTWRAP);
        payload->SetMaxLength(static_cast<unsigned long>(MaxPayload * 2 + 65536));
        root->Add(payload, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

        row = new wxBoxSizer(wxHORIZONTAL);
        templates = new wxChoice(page, wxID_ANY);
        templates->SetMinSize(owner.FromDIP(wxSize(155, -1)));
        row->Add(templates, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
        Button(page, row, "Load template", [this] { LoadTemplate(); });
        Button(page, row, "Save template", [this] { SaveTemplate(); });
        Button(page, row, "Delete template", [this] { DeleteTemplate(); });
        root->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

        row = new wxBoxSizer(wxHORIZONTAL);
        Button(page, row, "Publish", [this] { Send(active, Compose()); });
        sendRequest = Button(page, row, "Send request", [this] { StartRequest(); });
        Button(page, row, "Schedule", [this] { Schedule(); });
        Button(page, row, "Stop scheduled publish", [this]
        {
            series.reset();
            SetNotice("Scheduled publishing stopped.");
        });
        row->AddStretchSpacer();
        Button(page, row, "Clear retained", [this]
        {
            Publish message;
            message.topic = Utf8(publishTopic->GetValue());
            if(!IsTopic(message.topic))
                throw std::runtime_error("Enter the exact topic to clear.");
            if(workspace.Status(active) != State::Online)
                throw std::runtime_error("Connect to the broker before clearing a retained message.");
            if(wxMessageBox("Clear the broker's retained message for " + Wx(message.topic) + "?",
                "MQTT Client", wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, &owner) == wxYES)
            {
                message.qos = std::max(0, publishQos->GetSelection());
                message.retain = true;
                Send(active, std::move(message));
            }
        });
        root->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    }

    void BuildLog()
    {
        wxBoxSizer* root = nullptr;
        auto* page = Tab("Log", root);
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        logFilter = new wxSearchCtrl(page, wxID_ANY);
        logFilter->SetDescriptiveText("Filter by topic or result");
        row->Add(logFilter, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);
        directionFilter = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            ChoiceLabels({"All directions", "RX", "TX", "Connection", "Subscription"}));
        directionFilter->SetSelection(0);
        row->Add(directionFilter, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);
        qosFilter = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
            ChoiceLabels({"All QoS", "QoS 0", "QoS 1", "QoS 2"}));
        qosFilter->SetSelection(0);
        row->Add(qosFilter, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);
        onlyActiveLog = new wxCheckBox(page, wxID_ANY, "Active profile only");
        onlyActiveLog->SetValue(true);
        row->Add(onlyActiveLog, 0, wxALIGN_CENTER_VERTICAL);
        root->Add(row, 0, wxEXPAND | wxALL, 8);
        const auto changed = [this](wxCommandEvent&) { logDirty = true; };
        logFilter->Bind(wxEVT_TEXT, changed);
        directionFilter->Bind(wxEVT_CHOICE, changed);
        qosFilter->Bind(wxEVT_CHOICE, changed);
        onlyActiveLog->Bind(wxEVT_CHECKBOX, changed);

        row = new wxBoxSizer(wxHORIZONTAL);
        Button(page, row, "Record", [this]
        {
            recording = true;
            SetNotice("Recording MQTT traffic from all profiles.");
        });
        Button(page, row, "Stop recording", [this]
        {
            recording = false;
            SetNotice(wxString::Format("Recorded %zu rows. %zu older rows removed at the recording limit.",
                recorded.entries.size(), recorded.removed));
        });
        pause = new wxToggleButton(page, wxID_ANY, "Pause view");
        pause->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent&)
        {
            if(pause->GetValue())
                pausedRows = log.entries;
            else
                pausedRows.clear();
            logDirty = true;
        });
        row->Add(pause, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 5);
        autoScroll = new wxCheckBox(page, wxID_ANY, "Auto-scroll");
        autoScroll->SetValue(true);
        row->Add(autoScroll, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        Button(page, row, "Clear", [this]
        {
            log = {};
            recorded = {};
            pausedRows.clear();
            logDirty = true;
            logDetails->Clear();
        });
        row->AddStretchSpacer();
        Button(page, row, "Export log", [this] { ExportTraffic(false); });
        Button(page, row, "Export recording", [this] { ExportTraffic(true); });
        root->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

        traffic = new TrafficList(page);
        traffic->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent&) { ShowLogDetails(); });
        root->Add(traffic, 2, wxEXPAND | wxLEFT | wxRIGHT, 8);
        logDetails = new wxTextCtrl(page, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize,
            wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP);
        root->Add(logDetails, 1, wxEXPAND | wxALL, 8);
    }

    void BuildWatch()
    {
        wxBoxSizer* root = nullptr;
        auto* page = Tab("Watch", root);
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        Button(page, row, "Add watch", [this] { EditWatch(-1); });
        Button(page, row, "Edit", [this] { EditWatch(Selection(watches)); });
        Button(page, row, "Remove", [this]
        {
            auto profile = Current();
            if(const auto selected = Selection(watches); selected >= 0)
            {
                profile.watches.erase(profile.watches.begin() + selected);
                workspace.SaveProfile(std::move(profile));
                watchSamples.erase(active);
                RefreshWatches(false);
            }
        });
        root->Add(row, 0, wxEXPAND | wxALL, 8);
        watches = List(page, {{"Name", 140}, {"Topic", 215}, {"JSON pointer", 120},
            {"Latest value", 180}, {"Updated", 110}, {"Status", 75}});
        watches->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent&) { RefreshPlot(); });
        watches->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& event)
        {
            try { EditWatch(event.GetIndex()); }
            catch(const std::exception& error) { ShowError(error.what()); }
        });
        root->Add(watches, 1, wxEXPAND | wxLEFT | wxRIGHT, 8);
        plot = new WatchPlot(page);
        root->Add(plot, 1, wxEXPAND | wxALL, 8);
    }

    void RefreshProfiles(std::string preferred = {})
    {
        if(preferred.empty())
            preferred = active;
        std::erase_if(observed, [&](const auto& item) { return !workspace.Find(item.first); });
        std::erase_if(watchSamples, [&](const auto& item) { return !workspace.Find(item.first); });
        std::erase_if(subscriptionResults, [&](const auto& item) { return !workspace.Find(item.first.first); });
        switching = true;
        profileChoice->Clear();
        connections->DeleteAllItems();
        long row = 0;
        for(const auto& profile : workspace.Profiles())
        {
            profileChoice->Append(Wx(profile.name));
            connections->InsertItem(row, Wx(profile.name));
            connections->SetItem(row, 1, Wx(profile.uri));
            connections->SetItem(row, 2, profile.mqtt5 ? "MQTT 5.0" : "MQTT 3.1.1");
            connections->SetItem(row, 3, Wx(profile.clientId));
            connections->SetItem(row, 4, StateName(workspace.Status(profile.id)));
            connections->SetItem(row, 5, profile.autoConnect ? "Yes" : "");
            ++row;
        }
        switching = false;
        if(!workspace.Find(preferred))
            preferred = workspace.Profiles().empty() ? std::string{} : workspace.Profiles().front().id;
        Activate(preferred);
    }

    void Activate(const std::string& id)
    {
        switching = true;
        const bool changed = active != id;
        active = id;
        long index = 0;
        for(const auto& profile : workspace.Profiles())
        {
            if(profile.id == id)
            {
                profileChoice->SetSelection(static_cast<int>(index));
                connections->SetItemState(index, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
                break;
            }
            ++index;
        }
        switching = false;
        if(changed)
        {
            publishProperties = {};
            if(const auto* profile = workspace.Find(active))
                SetNotice("Selected broker profile " + Wx(profile->name) + ".");
            else
                SetNotice("Create a broker profile to get started.");
        }
        RefreshSubscriptions();
        RefreshTemplates();
        RefreshWatches(false);
        RefreshTopics(false);
        RefreshConnectionState();
        logDirty = true;
    }

    void RefreshConnectionState()
    {
        const auto state = workspace.Status(active);
        const auto* profile = workspace.Find(active);
        const auto statistics = workspace.Statistics(active);
        const bool connected = state == State::Online;
        const bool pending = state == State::Connecting || state == State::Retrying || state == State::Disconnecting;
        connectButton->Enable(profile && !connected && state != State::Connecting && state != State::Disconnecting);
        disconnectButton->Enable(profile && (connected || pending || statistics.queued > 0));
        const auto wording = !profile ? "No profile selected" : StateName(state);
        if(status->GetLabel() != wording)
        {
            status->SetLabel(wording);
            status->SetForegroundColour(connected ? wxColour(18, 136, 75)
                : state == State::Error ? wxColour(182, 43, 43) : wxNullColour);
            subscriptionsDirty = true;
        }
        const auto summary = profile ? wxString::Format("RX %llu   TX %llu   Queued %zu   Dropped %llu",
            static_cast<unsigned long long>(statistics.rx), static_cast<unsigned long long>(statistics.tx),
            statistics.queued, static_cast<unsigned long long>(statistics.dropped)) : wxString{};
        if(counters->GetLabel() != summary)
        {
            counters->SetLabel(summary);
            owner.Layout();
        }
        propertiesButton->Enable(profile && profile->mqtt5);
        requestPreset->Enable(profile && profile->mqtt5);
        sendRequest->Enable(profile && profile->mqtt5 && connected && !request.has_value());

        long row = 0;
        for(const auto& item : workspace.Profiles())
        {
            const auto name = StateName(workspace.Status(item.id));
            if(connections->GetItemText(row, 4) != name)
                connections->SetItem(row, 4, name);
            ++row;
        }
    }

    void RefreshSubscriptions(long select = -1)
    {
        const auto* profile = workspace.Find(active);
        subscriptions->DeleteAllItems();
        if(!profile)
            return;
        std::erase_if(subscriptionResults, [&](const auto& item)
        {
            return item.first.first == active && !std::ranges::contains(profile->subscriptions,
                item.first.second, &Subscription::filter);
        });
        long row = 0;
        for(const auto& sub : profile->subscriptions)
        {
            subscriptions->InsertItem(row, Wx(sub.filter));
            subscriptions->SetItem(row, 1, Wx(sub.group));
            subscriptions->SetItem(row, 2, wxString::Format("%d", sub.qos));
            subscriptions->SetItem(row, 3, sub.enabled ? "Yes" : "No");
            const auto report = subscriptionResults.find({active, sub.filter});
            wxString broker = workspace.Subscribed(active, sub.filter) ? "Subscribed" : "";
            if(report != subscriptionResults.end() && workspace.Status(active) == State::Online)
                broker = Wx(report->second);
            subscriptions->SetItem(row++, 4, broker);
        }
        if(select >= 0 && select < row)
            subscriptions->SetItemState(select, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
    }

    void EditSubscription(long selected, const std::string& topic = {})
    {
        auto profile = Current();
        if(selected < 0 && topic.empty() && profile.subscriptions.size() >= MaxSubscriptions)
            throw std::runtime_error("This profile reached the subscription limit.");
        Subscription sub;
        if(selected >= 0)
            sub = profile.subscriptions.at(static_cast<std::size_t>(selected));
        else
            sub.filter = topic;
        Form form(&owner, selected >= 0 ? "Edit MQTT subscription" : "Add MQTT subscription", 430);
        form.Text("Topic filter", sub.filter);
        form.Text("Group", sub.group);
        form.Choose("QoS", {"0", "1", "2"}, sub.qos);
        form.Flag("Enabled", sub.enabled);
        form.Flag("MQTT 5 No Local", sub.noLocal);
        form.Flag("MQTT 5 Retain As Published", sub.retainAsPublished);
        form.Choose("MQTT 5 retained messages", {"Always on subscribe", "Only for a new subscription", "Do not send"}, sub.retainHandling);
        form.Integer("MQTT 5 subscription identifier", sub.subscriptionId);
        if(!profile.mqtt5)
            for(const auto* field : {"MQTT 5 No Local", "MQTT 5 Retain As Published", "MQTT 5 retained messages", "MQTT 5 subscription identifier"})
                form.Disable(field);
        if(form.Run([&]
        {
            Subscription updated{
                form.Get("Topic filter"), form.Get("Group"), form.Number("QoS"), form.Enabled("Enabled"),
                form.Enabled("MQTT 5 No Local"), form.Enabled("MQTT 5 Retain As Published"),
                form.Number("MQTT 5 retained messages"), form.Number("MQTT 5 subscription identifier")
            };
            auto edited = profile;
            if(selected >= 0)
                edited.subscriptions.at(static_cast<std::size_t>(selected)) = updated;
            else
                edited.subscriptions.push_back(updated);
            workspace.SaveProfile(std::move(edited));
            subscriptionResults.erase({active, sub.filter});
            subscriptionResults.erase({active, updated.filter});
        }))
            RefreshSubscriptions(selected >= 0 ? selected : static_cast<long>(profile.subscriptions.size()));
    }

    void SetGroup(bool enabled)
    {
        auto profile = Current();
        const auto selected = Selection(subscriptions);
        if(selected < 0)
            return;
        const auto group = profile.subscriptions.at(static_cast<std::size_t>(selected)).group;
        if(group.empty())
            throw std::runtime_error("Select a subscription with a group name.");
        for(auto& sub : profile.subscriptions)
        {
            if(sub.group == group)
            {
                sub.enabled = enabled;
                subscriptionResults.erase({active, sub.filter});
            }
        }
        workspace.SaveProfile(std::move(profile));
        RefreshSubscriptions(selected);
    }

    [[nodiscard]] std::string SelectedTopic() const
    {
        const auto item = topics->GetSelection();
        if(!item.IsOk())
            return {};
        const auto* data = static_cast<TopicData*>(topics->GetItemData(item));
        return data ? data->topic : std::string{};
    }

    void RefreshTopics(bool retainSelection = true)
    {
        const auto selection = retainSelection ? SelectedTopic() : std::string{};
        topics->Freeze();
        topics->DeleteAllItems();
        const auto root = topics->AddRoot("Topics");
        const auto found = observed.find(active);
        if(found != observed.end())
        {
            std::map<std::string, wxTreeItemId> nodes;
            for(const auto& [topic, event] : found->second)
            {
                auto parent = root;
                std::size_t start = 0;
                while(true)
                {
                    const auto end = topic.find('/', start);
                    const auto part = std::string_view(topic).substr(start, end == topic.npos ? topic.npos : end - start);
                    const auto key = topic.substr(0, end);
                    auto [node, inserted] = nodes.try_emplace(key);
                    if(inserted)
                    {
                        node->second = topics->AppendItem(parent, part.empty() ? wxString("(empty level)") : Wx(part));
                        if(parent == root)
                            topics->Expand(root);
                    }
                    parent = node->second;
                    if(end == topic.npos)
                    {
                        topics->SetItemData(parent, new TopicData(topic));
                        if(topic == selection)
                            topics->SelectItem(parent);
                        break;
                    }
                    start = end + 1;
                }
            }
        }
        topics->Thaw();
        ShowTopic();
    }

    void ShowTopic()
    {
        const auto profile = observed.find(active);
        if(profile == observed.end())
        {
            topicDetails->Clear();
            return;
        }
        const auto topic = profile->second.find(SelectedTopic());
        if(topic == profile->second.end())
        {
            topicDetails->Clear();
            return;
        }
        const auto& event = topic->second;
        topicDetails->ChangeValue(Wx(event.topic) + "\n" + Timestamp(event) + "\n\n" + PayloadText(event, 8192, true));
    }

    [[nodiscard]] Publish Compose() const
    {
        const auto& profile = Current();
        Publish message = profile.mqtt5 ? publishProperties : Publish{};
        message.topic = Utf8(publishTopic->GetValue());
        message.qos = std::max(0, publishQos->GetSelection());
        message.retain = retain->GetValue();
        const auto text = Utf8(payload->GetValue());
        if(encoding->GetSelection() == 2)
            message.payload = DecodeHex(text);
        else
        {
            if(encoding->GetSelection() == 1)
                (void)JsonFormat(text);
            message.payload = text;
        }
        mqtt::Validate(message, profile.mqtt5);
        return message;
    }

    void Send(const std::string& id, Publish message)
    {
        const auto token = workspace.Send(id, std::move(message));
        SetNotice("Publish " + Wx(token) + ". See the Log tab for the delivery result.");
    }

    void LoadPayload()
    {
        wxFileDialog chooser(&owner, "Load an MQTT payload", {}, {}, "All files (*.*)|*.*",
            wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if(chooser.ShowModal() != wxID_OK)
            return;
        wxFile file(chooser.GetPath());
        const auto length = file.IsOpened() ? file.Length() : wxInvalidOffset;
        if(length < 0 || length > static_cast<wxFileOffset>(MaxPayload))
            throw std::runtime_error("The payload file could not be opened or exceeds 4 MiB.");
        std::string bytes(static_cast<std::size_t>(length), '\0');
        if(length != 0 && file.Read(bytes.data(), bytes.size()) != length)
            throw std::runtime_error("Could not read the complete payload file.");
        payload->ChangeValue(Wx(EncodeHex(bytes)));
        encoding->SetSelection(2);
    }

    void RefreshTemplates(int select = 0)
    {
        templates->Clear();
        if(const auto* profile = workspace.Find(active))
        {
            for(const auto& item : profile->templates)
                templates->Append(Wx(item.name));
            if(!profile->templates.empty())
                templates->SetSelection(std::clamp(select, 0, static_cast<int>(profile->templates.size()) - 1));
        }
    }

    void LoadTemplate()
    {
        const auto& profile = Current();
        const int selected = templates->GetSelection();
        if(selected == wxNOT_FOUND)
            return;
        const auto& item = profile.templates.at(static_cast<std::size_t>(selected));
        publishProperties = item.message;
        publishProperties.payload.clear();
        publishTopic->ChangeValue(Wx(item.message.topic));
        publishQos->SetSelection(item.message.qos);
        retain->SetValue(item.message.retain);
        const bool hex = item.encoding == "Hex" || !ValidUtf8(item.message.payload);
        encoding->SetSelection(hex ? 2 : item.encoding == "JSON" ? 1 : 0);
        payload->ChangeValue(Wx(hex ? EncodeHex(item.message.payload) : item.message.payload));
    }

    void SaveTemplate()
    {
        auto profile = Current();
        auto message = Compose();
        wxTextEntryDialog prompt(&owner, "Template name", "Save publish template", templates->GetStringSelection());
        if(prompt.ShowModal() != wxID_OK)
            return;
        const auto name = Utf8(prompt.GetValue().Trim().Trim(false));
        if(name.empty())
            throw std::runtime_error("Enter a template name.");
        PublishTemplate item{name, Utf8(encoding->GetStringSelection()), std::move(message)};
        const auto existing = std::ranges::find(profile.templates, name, &PublishTemplate::name);
        int select = static_cast<int>(existing - profile.templates.begin());
        if(existing == profile.templates.end())
            profile.templates.push_back(std::move(item));
        else if(wxMessageBox("Replace the existing template?", "MQTT Client",
            wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, &owner) == wxYES)
            *existing = std::move(item);
        else
            return;
        workspace.SaveProfile(std::move(profile));
        RefreshTemplates(select);
    }

    void DeleteTemplate()
    {
        auto profile = Current();
        const auto selected = templates->GetSelection();
        if(selected != wxNOT_FOUND)
        {
            profile.templates.erase(profile.templates.begin() + selected);
            workspace.SaveProfile(std::move(profile));
            RefreshTemplates(selected);
        }
    }

    void Schedule()
    {
        auto message = Compose();
        if(series)
            throw std::runtime_error("Stop the current schedule before starting another.");
        Form form(&owner, "Schedule MQTT publishes", 300);
        form.Integer("Number of publishes", 10);
        form.Integer("Interval (ms)", 1000);
        (void)form.Run([&]
        {
            const int count = form.Number("Number of publishes");
            const int interval = form.Number("Interval (ms)");
            if(count < 1 || count > 10000 || interval < 50 || interval > 3600000)
                throw std::runtime_error("Choose 1 to 10000 publishes and an interval of 50 to 3600000 ms.");
            series = Series{active, std::move(message), count, std::chrono::milliseconds(interval), Clock::now()};
        });
    }

    void StartRequest()
    {
        auto profile = Current();
        auto message = Compose();
        if(message.responseTopic.empty())
            throw std::runtime_error("Set a response topic in MQTT 5 properties or load the request preset.");
        if(message.correlationHex.empty())
            message.correlationHex = NewId();
        message.correlationHex = EncodeHex(DecodeHex(message.correlationHex, 65535));
        Form form(&owner, "Send MQTT request", 285);
        form.Text("Response topic", message.responseTopic);
        form.Disable("Response topic");
        form.Integer("Reply timeout (s)", 10);
        (void)form.Run([&]
        {
            const int timeout = form.Number("Reply timeout (s)");
            if(timeout < 1 || timeout > 600)
                throw std::runtime_error("Choose a reply timeout between 1 and 600 seconds.");
            auto existing = std::ranges::find(profile.subscriptions, message.responseTopic, &Subscription::filter);
            if(existing == profile.subscriptions.end())
            {
                profile.subscriptions.push_back({message.responseTopic, "Request replies",
                    std::min(message.qos, 1), true, true, false, 2});
                workspace.SaveProfile(profile);
                RefreshSubscriptions();
            }
            else if(!existing->enabled)
            {
                existing->enabled = true;
                workspace.SaveProfile(profile);
                RefreshSubscriptions();
            }
            request = Request{profile.id, std::move(message), Clock::now() + std::chrono::seconds(timeout)};
            // Generate a new correlation value for the next request.
            publishProperties.correlationHex.clear();
            SetNotice("Waiting for the broker to confirm the reply subscription.");
        });
    }

    void AdvanceWork(Clock::time_point now)
    {
        if(series && now >= series->next)
        {
            try
            {
                Send(series->profile, series->message);
                if(--series->remaining == 0)
                {
                    series.reset();
                    SetNotice("Scheduled publishing completed. See the Log tab for delivery results.");
                }
                else
                    series->next = now + series->interval;
            }
            catch(const std::exception& error)
            {
                series.reset();
                SetNotice("Scheduled publishing stopped. " + Wx(error.what()));
            }
        }
        if(!request)
            return;
        if(now >= request->deadline)
        {
            SetNotice(request->sent ? "No matching reply arrived before the timeout."
                : "The broker did not confirm the reply subscription before the timeout.");
            request.reset();
        }
        else if(!request->sent && workspace.Subscribed(request->profile, request->message.responseTopic))
        {
            try
            {
                Send(request->profile, request->message);
                request->sent = true;
                SetNotice("Request published. Waiting for a reply with matching correlation data.");
            }
            catch(const std::exception& error)
            {
                SetNotice("Request failed. " + Wx(error.what()));
                request.reset();
            }
        }
    }

    void EditWatch(long selected, const std::string& topic = {})
    {
        auto profile = Current();
        Watch watch;
        if(selected >= 0)
            watch = profile.watches.at(static_cast<std::size_t>(selected));
        else
        {
            watch.topic = topic;
            watch.name = topic;
        }
        Form form(&owner, "MQTT watch", 340);
        form.Text("Name", watch.name);
        form.Text("Topic", watch.topic);
        form.Text("JSON pointer", watch.jsonPointer);
        form.Help("JSON pointer", "For example /sensor/temperature or /samples/0. Leave blank to watch the entire payload.");
        form.Integer("Stale after (s)", watch.staleSeconds);
        if(form.Run([&]
        {
            Watch updated{form.Get("Name"), form.Get("Topic"), form.Get("JSON pointer"), form.Number("Stale after (s)")};
            if(selected >= 0)
                profile.watches.at(static_cast<std::size_t>(selected)) = updated;
            else
                profile.watches.push_back(updated);
            workspace.SaveProfile(profile);
            watchSamples.erase(active);
        }))
            RefreshWatches(false);
    }

    void RefreshWatches(bool preserve)
    {
        const auto selected = preserve ? Selection(watches) : -1;
        const auto* profile = workspace.Find(active);
        if(!preserve || !profile || static_cast<std::size_t>(watches->GetItemCount()) != profile->watches.size())
            watches->DeleteAllItems();
        if(!profile)
        {
            plot->SetSamples({});
            return;
        }
        const auto found = watchSamples.find(active);
        const auto now = Clock::now();
        for(std::size_t i = 0; i < profile->watches.size(); ++i)
        {
            const auto& watch = profile->watches[i];
            const auto row = static_cast<long>(i);
            if(row == watches->GetItemCount())
                watches->InsertItem(row, Wx(watch.name));
            watches->SetItem(row, 1, Wx(watch.topic));
            watches->SetItem(row, 2, Wx(watch.jsonPointer));
            if(found != watchSamples.end() && i < found->second.size() && found->second[i].updated != Clock::time_point{})
            {
                const auto& sample = found->second[i];
                watches->SetItem(row, 3, sample.value);
                watches->SetItem(row, 4, sample.timestamp);
                watches->SetItem(row, 5, now - sample.updated >= std::chrono::seconds(watch.staleSeconds) ? "Stale" : "Live");
            }
            else
            {
                watches->SetItem(row, 3, "");
                watches->SetItem(row, 4, "");
                watches->SetItem(row, 5, "Waiting");
            }
        }
        if(selected >= 0 && selected < watches->GetItemCount() && Selection(watches) != selected)
            watches->SetItemState(selected, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
        RefreshPlot();
    }

    void RefreshPlot()
    {
        const auto selected = Selection(watches);
        const auto found = watchSamples.find(active);
        if(selected >= 0 && found != watchSamples.end() && static_cast<std::size_t>(selected) < found->second.size())
            plot->SetSamples(found->second[static_cast<std::size_t>(selected)].history);
        else
            plot->SetSamples({});
    }

    void Observe(const Record& record, Clock::time_point now)
    {
        const auto& event = record.event;
        auto& tree = observed[record.profileId];
        // Limit topic depth before constructing the visible tree and keep only
        // a preview in the topic index. The traffic log keeps the captured bytes.
        if(event.topic.size() <= 2048 && std::ranges::count(event.topic, '/') <= 64)
        {
            auto found = tree.find(event.topic);
            const bool newTopic = found == tree.end();
            if(newTopic && tree.size() >= 256)
            {
                const auto oldest = std::ranges::min_element(tree, {},
                    [](const auto& pair) { return pair.second.timestamp; });
                tree.erase(oldest);
            }
            Event preview;
            preview.topic = event.topic;
            preview.timestamp = event.timestamp;
            preview.payload = event.payload.substr(0, 8192);
            preview.payloadSize = event.payloadSize;
            tree.insert_or_assign(event.topic, std::move(preview));
            if(record.profileId == active)
            {
                topicTreeDirty |= newTopic;
                topicDetailDirty |= event.topic == SelectedTopic();
            }
        }

        if(request && request->sent && record.profileId == request->profile
            && event.topic == request->message.responseTopic && event.correlationHex == request->message.correlationHex)
        {
            SetNotice("Received a matching reply on " + Wx(event.topic) + ". See the Log tab for the payload.");
            request.reset();
        }

        const auto* profile = workspace.Find(record.profileId);
        if(!profile || profile->watches.empty())
            return;
        auto& samples = watchSamples[record.profileId];
        samples.resize(profile->watches.size());
        for(std::size_t i = 0; i < profile->watches.size(); ++i)
        {
            const auto& watch = profile->watches[i];
            if(watch.topic != event.topic)
                continue;
            auto& sample = samples[i];
            sample.updated = now;
            sample.timestamp = Timestamp(event);
            if(watch.jsonPointer.empty())
                sample.value = PayloadText(event, 120);
            else
                sample.value = "JSON field unavailable";
            if(event.payload.size() != event.payloadSize || event.payload.size() > 256 * 1024)
                continue;
            try
            {
                const double value = WatchValue(event.payload, watch.jsonPointer);
                if(!std::isfinite(value))
                    continue;
                sample.value = wxString::Format("%.10g", value);
                sample.history.emplace_back(now, value);
                if(sample.history.size() > 240)
                    sample.history.pop_front();
            }
            catch(const std::exception&)
            {
                // A watch can display a textual payload between numeric samples.
            }
        }
    }

    void RefreshTraffic()
    {
        std::vector<RecordPtr> rows;
        const auto& source = pause->GetValue() ? pausedRows : log.entries;
        const auto search = logFilter->GetValue().Lower();
        const int direction = directionFilter->GetSelection();
        static constexpr EventKind directionKinds[]{
            EventKind::Connection, EventKind::Received, EventKind::Published, EventKind::Connection, EventKind::Subscription
        };
        const int qos = qosFilter->GetSelection();
        for(const auto& record : source)
        {
            const auto& event = record->event;
            if(onlyActiveLog->GetValue() && record->profileId != active)
                continue;
            if(direction > 0 && event.kind != directionKinds[direction])
                continue;
            if(qos > 0 && event.qos != qos - 1)
                continue;
            if(!search.empty() && !Wx(event.topic).Lower().Contains(search)
                && !Wx(event.result).Lower().Contains(search))
                continue;
            rows.push_back(record);
        }
        traffic->SetRows(std::move(rows), autoScroll->GetValue() && !pause->GetValue());
        ShowLogDetails();
        logDirty = false;
    }

    void ShowLogDetails()
    {
        const auto selected = traffic->Selected();
        if(!selected)
        {
            if(!logDetails->IsEmpty())
                logDetails->Clear();
            return;
        }
        if(lastDetail.lock() == selected && !logDetails->IsEmpty())
            return;
        lastDetail = selected;
        const auto& event = selected->event;
        auto text = Timestamp(event, true) + "  " + Wx(selected->profileName) + "  " + Direction(event.kind);
        if(!event.topic.empty())
            text += "\nTopic: " + Wx(event.topic);
        if(!event.result.empty())
            text += "\n" + Wx(event.result);
        if(event.reason >= 0)
            text += wxString::Format("\nReason / granted QoS: %d (0x%02X)", event.reason, event.reason);
        if(event.qos >= 0)
            text += wxString::Format("\nQoS: %d   Retain: %d   Duplicate: %d   Payload bytes: %zu",
                event.qos, event.retain, event.duplicate, event.payloadSize);
        if(!event.requestId.empty())
            text += "\nPublish ID: " + Wx(event.requestId);
        if(!event.properties.empty())
            text += "\n\nProperties\n" + Wx(event.properties);
        if(!event.payload.empty())
            text += "\n\nPayload\n" + PayloadText(event, 65536, true);
        logDetails->ChangeValue(text);
    }

    void ExportTraffic(bool recordingOnly)
    {
        wxFileDialog chooser(&owner, recordingOnly ? "Export MQTT recording" : "Export MQTT traffic",
            {}, "mqtt-log.jsonl", "JSON Lines (*.jsonl)|*.jsonl|CSV (*.csv)|*.csv",
            wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if(chooser.ShowModal() != wxID_OK)
            return;
        const auto& source = recordingOnly ? recorded : log;
        const bool json = chooser.GetFilterIndex() == 0;
        wxTempFile file(chooser.GetPath());
        if(!file.IsOpened())
            throw std::runtime_error("Could not open the log export.");
        if(!json)
        {
            constexpr std::string_view header = "Time UTC,Profile,Direction,Topic,QoS,Payload bytes,Payload hex,"
                "Retain,Duplicate,Reason,Result,Publish ID,Properties\r\n";
            if(!file.Write(header.data(), header.size()))
                throw std::runtime_error("Could not write the log export.");
        }
        for(const auto& record : source.entries)
        {
            const auto line = ExportRow(*record, json);
            if(!file.Write(line.data(), line.size()))
                throw std::runtime_error("Could not write the log export.");
        }
        if(!file.Commit())
            throw std::runtime_error("Could not save the log export.");
        SetNotice(wxString::Format("Exported %zu rows.", source.entries.size()));
    }

    void Tick()
    {
        const auto now = Clock::now();
        if(now < nextPoll)
            return;
        nextPoll = now + 50ms;
        try
        {
            for(auto& record : workspace.Poll())
            {
                const auto& event = record.event;
                if(event.kind == EventKind::Received)
                    Observe(record, now);
                else if(event.kind == EventKind::Subscription)
                {
                    const auto key = std::pair(record.profileId, event.topic);
                    subscriptionResults.insert_or_assign(key, event.result);
                    subscriptionsDirty |= record.profileId == active;
                }
                else if(event.kind == EventKind::Connection)
                {
                    if(record.profileId == active)
                        SetNotice(Wx(event.result));
                    if(event.result == "Connected, new session")
                        std::erase_if(subscriptionResults, [&](const auto& item) { return item.first.first == record.profileId; });
                }
                auto row = std::make_shared<Record>(std::move(record));
                log.Add(row);
                if(recording)
                    recorded.Add(row);
                logDirty |= !pause->GetValue();
            }

            AdvanceWork(now);
            RefreshConnectionState();
            if(subscriptionsDirty)
            {
                RefreshSubscriptions(Selection(subscriptions));
                subscriptionsDirty = false;
            }
            if(now >= nextView)
            {
                nextView = now + 160ms;
                const auto tab = tabs->GetSelection();
                if(tab == 1)
                {
                    if(topicTreeDirty)
                    {
                        RefreshTopics();
                        topicTreeDirty = false;
                        topicDetailDirty = false;
                    }
                    else if(topicDetailDirty)
                    {
                        ShowTopic();
                        topicDetailDirty = false;
                    }
                }
                if(tab == 3 && logDirty)
                    RefreshTraffic();
                if(tab == 4)
                    RefreshWatches(true);
            }
        }
        catch(const std::exception& error)
        {
            SetNotice(Wx(error.what()));
            nextPoll = now + 1s;
        }
    }

    Panel& owner;
    Workspace& workspace;
    std::string active;
    bool switching = false;
    wxAuiNotebook* tabs = nullptr;
    wxChoice* profileChoice = nullptr;
    wxButton* connectButton = nullptr;
    wxButton* disconnectButton = nullptr;
    wxStaticText* status = nullptr;
    wxStaticText* counters = nullptr;
    wxStaticText* notice = nullptr;
    wxListCtrl* connections = nullptr;
    wxListCtrl* subscriptions = nullptr;
    wxTreeCtrl* topics = nullptr;
    wxTextCtrl* topicDetails = nullptr;
    wxTextCtrl* publishTopic = nullptr;
    wxTextCtrl* payload = nullptr;
    wxChoice* publishQos = nullptr;
    wxCheckBox* retain = nullptr;
    wxChoice* encoding = nullptr;
    wxChoice* templates = nullptr;
    wxButton* propertiesButton = nullptr;
    wxButton* requestPreset = nullptr;
    wxButton* sendRequest = nullptr;
    wxSearchCtrl* logFilter = nullptr;
    wxChoice* directionFilter = nullptr;
    wxChoice* qosFilter = nullptr;
    wxCheckBox* onlyActiveLog = nullptr;
    wxCheckBox* autoScroll = nullptr;
    wxToggleButton* pause = nullptr;
    TrafficList* traffic = nullptr;
    wxTextCtrl* logDetails = nullptr;
    wxListCtrl* watches = nullptr;
    WatchPlot* plot = nullptr;
    Buffer log;
    Buffer recorded;
    std::deque<RecordPtr> pausedRows;
    std::weak_ptr<const Record> lastDetail;
    bool recording = false;
    bool logDirty = true;
    bool topicTreeDirty = true;
    bool topicDetailDirty = false;
    bool subscriptionsDirty = false;
    std::map<std::pair<std::string, std::string>, std::string> subscriptionResults;
    std::map<std::string, std::map<std::string, Event>> observed;
    std::map<std::string, std::vector<WatchSample>> watchSamples;
    Publish publishProperties;
    std::optional<Series> series;
    std::optional<Request> request;
    Clock::time_point nextPoll;
    Clock::time_point nextView;
};

Panel::Panel(wxWindow* parent, Workspace& workspace, const wxSize& size)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, size), m_impl(std::make_unique<Impl>(*this, workspace))
{
}

Panel::~Panel() = default;
void Panel::On10MsTimer() { m_impl->Tick(); }
}
