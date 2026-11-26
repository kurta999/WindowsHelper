#include "pch.hpp"
#include "gui/ProtocolServersPanel.hpp"
#include "gui/ProtocolServersWorkspace.hpp"
#include "ModbusRegisterValueCodec.hpp"

#include <wx/filedlg.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/scrolwin.h>
#include <wx/spinctrl.h>

#include <bit>
#include <charconv>

namespace protocol_servers
{
namespace
{
wxString Wx(std::string_view value)
{
    return wxString::FromUTF8(value.data(), value.size());
}

std::string Text(const wxTextCtrl& field)
{
    const auto value = field.GetValue().utf8_string();
    return value.size() ? std::string(value.data(), value.size()) : std::string{};
}

std::filesystem::path Path(const wxString& value)
{
    const auto utf8 = value.utf8_string();
    return utf8.size() ? std::filesystem::path(std::u8string(utf8.data(), utf8.data() + utf8.size()))
        : std::filesystem::path{};
}

wxString PathText(const std::filesystem::path& path)
{
    const auto value = path.generic_u8string();
    return wxString::FromUTF8(reinterpret_cast<const char*>(value.data()), value.size());
}

wxButton* Button(wxWindow* parent, wxSizer& row, const wxString& text, auto handler)
{
    auto* control = new wxButton(parent, wxID_ANY, text);
    row.Add(control, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    control->Bind(wxEVT_BUTTON, [parent, handler](wxCommandEvent&)
    {
        try { handler(); }
        catch(const std::exception& error)
        {
            wxMessageBox(Wx(error.what()), "Protocol Servers", wxOK | wxICON_ERROR, parent);
        }
    });
    return control;
}

wxCheckBox* Check(wxWindow* parent, wxSizer& row, const wxString& text, bool enabled)
{
    auto* control = new wxCheckBox(parent, wxID_ANY, text);
    control->SetValue(enabled);
    row.Add(control, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    return control;
}

void Label(wxWindow* parent, wxSizer& row, const wxString& text)
{
    row.Add(new wxStaticText(parent, wxID_ANY, text), 0, wxRIGHT, 5);
}

wxTextCtrl* Field(wxWindow* parent, wxSizer& row, const wxString& label, const wxString& value, int width = -1)
{
    Label(parent, row, label);
    auto* control = new wxTextCtrl(parent, wxID_ANY, value, wxDefaultPosition, wxSize(width, -1));
    row.Add(control, width < 0 ? 1 : 0, wxRIGHT, 8);
    return control;
}

wxSpinCtrl* Spin(wxWindow* parent, wxSizer& row, const wxString& label, int min, int max, int value, int width = 75)
{
    Label(parent, row, label);
    auto* control = new wxSpinCtrl(parent, wxID_ANY, {}, wxDefaultPosition, wxSize(width, -1),
        wxSP_ARROW_KEYS, min, max, value);
    row.Add(control, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    return control;
}

wxChoice* Choice(wxWindow* parent, wxSizer& row, const wxString& label,
    std::initializer_list<const char*> items, int selection)
{
    Label(parent, row, label);
    auto* control = new wxChoice(parent, wxID_ANY);
    for(const auto item : items)
        control->Append(item);
    control->SetSelection(selection);
    row.Add(control, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    return control;
}

wxBoxSizer& Row(wxSizer& parent)
{
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    parent.Add(row, 0, wxEXPAND | wxBOTTOM, 6);
    return *row;
}

wxBoxSizer& PageLayout(wxScrolledWindow& window)
{
    auto* outer = new wxBoxSizer(wxVERTICAL);
    auto* content = new wxBoxSizer(wxVERTICAL);
    outer->Add(content, 1, wxEXPAND | wxALL, 8);
    window.SetSizer(outer);
    window.SetScrollRate(8, 8);
    return *content;
}

wxTextCtrl* LogField(wxWindow* parent, wxSizer& layout, const wxString& label, int height)
{
    Label(parent, layout, label);
    auto* log = new wxTextCtrl(parent, wxID_ANY, {}, wxDefaultPosition, wxSize(-1, height),
        wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP);
    layout.Add(log, 1, wxEXPAND | wxTOP, 6);
    return log;
}

void UpdateLabel(wxStaticText& control, const wxString& value)
{
    if(control.GetLabel() != value)
        control.SetLabel(value);
}

void SetLog(wxTextCtrl& control, const wxString& value)
{
    control.ChangeValue(value);
    control.ShowPosition(control.GetLastPosition());
}

template<typename T>
T ReadValue(std::string_view text)
{
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if(error != std::errc{} || end != text.data() + text.size())
        throw std::invalid_argument("Enter a number in the selected type's range.");
    return value;
}
}

class ModbusPage final : public wxScrolledWindow
{
public:
    ModbusPage(wxWindow* parent, Workspace& workspace) : wxScrolledWindow(parent), m_workspace(workspace)
    {
        auto& layout = PageLayout(*this);
        auto& commands = Row(layout);
        const auto& options = workspace.modbus_options;
        m_start = Button(this, commands, "Start", [this]
        {
            ReadOptions();
            m_workspace.StartModbus();
            Update();
        });
        m_stop = Button(this, commands, "Stop", [this]
        {
            m_workspace.modbus.Stop();
            m_workspace.modbus_error.clear();
            Update();
        });
        m_auto = Check(this, commands, "Start with WindowsHelper", workspace.modbus_auto_start);
        Button(this, commands, "Save settings and map", [this]
        {
            ReadOptions();
            m_workspace.Save();
        });

        auto& tcp = Row(layout);
        m_tcp = Check(this, tcp, "TCP", options.tcp);
        m_address = Field(this, tcp, "Bind address", Wx(options.address), 145);
        m_port = Spin(this, tcp, "Port", 1, 65535, options.port);
        auto& serial = Row(layout);
        m_rtu = Check(this, serial, "RTU", options.rtu);
        m_device = Field(this, serial, "Serial device", Wx(options.serial_device), 115);
        m_baud = Spin(this, serial, "Baud", 1, 4000000, options.baud, 90);
        m_parity = Choice(this, serial, "Parity", {"None", "Even", "Odd"}, static_cast<int>(options.parity));
        m_stopBits = Spin(this, serial, "Stop bits", 1, 2, options.stop_bits, 55);

        m_status = new wxStaticText(this, wxID_ANY, "");
        layout.Add(m_status, 0, wxEXPAND | wxBOTTOM, 6);
        auto& filters = Row(layout);
        m_unit = Spin(this, filters, "Unit", 0, 255, 1, 60);
        m_table = Choice(this, filters, "Table", {"Coils", "Discrete inputs", "Holding registers", "Input registers"}, 2);
        m_first = Spin(this, filters, "First address", 0, 65535, 0);
        Label(this, filters, "Up to 512 rows");
        m_registers = new wxListCtrl(this, wxID_ANY, wxDefaultPosition, wxSize(-1, 135), wxLC_REPORT | wxLC_SINGLE_SEL);
        m_registers->InsertColumn(0, "Wire address", wxLIST_FORMAT_RIGHT, 105);
        m_registers->InsertColumn(1, "Raw value", wxLIST_FORMAT_RIGHT, 95);
        m_registers->InsertColumn(2, "Hex", wxLIST_FORMAT_RIGHT, 95);
        layout.Add(m_registers, 1, wxEXPAND | wxBOTTOM, 6);

        auto& editor = Row(layout);
        m_registerAddress = Spin(this, editor, "Address", 0, 65535, 0);
        m_kind = Choice(this, editor, "Type", {"Unsigned 16", "Signed 16", "Unsigned 32", "Signed 32", "Float 32", "Boolean"}, 0);
        m_value = Field(this, editor, "Value", "0", 105);
        Button(this, editor, "Set", [this] { SetRegister(); });
        Button(this, editor, "Remove", [this]
        {
            m_workspace.map.Remove(Unit(), Table(), RegisterAddress());
            Update();
        });
        m_registers->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& event)
        {
            const auto index = static_cast<std::size_t>(event.GetIndex());
            if(index < m_shown.size())
            {
                m_registerAddress->SetValue(m_shown[index].address);
                m_kind->SetSelection(0);
                m_value->ChangeValue(wxString::Format("%u", unsigned(m_shown[index].value)));
            }
        });
        auto& files = Row(layout);
        Button(this, files, "Import map", [this] { TransferMap(true); });
        Button(this, files, "Export map", [this] { TransferMap(false); });
        Label(this, files, "32-bit values use high word first.");
        m_log = LogField(this, layout, "Recent requests", 85);
        FitInside();
        Update();
    }

    void Update()
    {
        const auto status = m_workspace.modbus.Status();
        wxString message = status.running ? "Running" : "Stopped";
        if(status.running && status.tcp_port)
            message += wxString::Format("   TCP port %u   Connected clients %u", unsigned(status.tcp_port), status.clients);
        const auto& error = m_workspace.modbus_error.empty() ? status.error : m_workspace.modbus_error;
        if(!error.empty())
            message = "Could not run. " + Wx(error);
        else if(!m_workspace.config_error.empty())
            message += "   " + Wx(m_workspace.config_error);
        UpdateLabel(*m_status, message);
        m_start->Enable(!status.running);
        m_stop->Enable(status.running || !error.empty());
        const std::array<wxWindow*, 8> settings{m_tcp, m_address, m_port, m_rtu, m_device, m_baud, m_parity, m_stopBits};
        for(auto* field : settings)
            field->Enable(!status.running);

        auto rows = m_workspace.map.Registers(Unit(), Table(), static_cast<std::uint16_t>(m_first->GetValue()), 512);
        if(rows != m_shown)
        {
            m_shown = std::move(rows);
            m_registers->Freeze();
            m_registers->DeleteAllItems();
            for(const auto& entry : m_shown)
            {
                const auto row = m_registers->InsertItem(m_registers->GetItemCount(),
                    wxString::Format("%u", unsigned(entry.address)));
                m_registers->SetItem(row, 1, wxString::Format("%u", unsigned(entry.value)));
                m_registers->SetItem(row, 2, wxString::Format("%04X", unsigned(entry.value)));
            }
            m_registers->Thaw();
        }
        auto requests = m_workspace.map.Requests();
        if(requests != m_requests)
        {
            m_requests = std::move(requests);
            wxString log;
            for(const auto& request : m_requests)
            {
                log += wxString::Format("%s  unit %u  function 0x%02X  ", request.serial ? "RTU" : "TCP",
                    unsigned(request.unit), unsigned(request.function));
                log += request.exception ? wxString::Format("exception 0x%02X\n", unsigned(request.exception)) : wxString("OK\n");
            }
            SetLog(*m_log, log);
        }
    }

private:
    std::uint8_t Unit() const { return static_cast<std::uint8_t>(m_unit->GetValue()); }
    modbus::SlaveTable Table() const { return static_cast<modbus::SlaveTable>(m_table->GetSelection()); }
    std::uint16_t RegisterAddress() const { return static_cast<std::uint16_t>(m_registerAddress->GetValue()); }

    void ReadOptions()
    {
        auto& options = m_workspace.modbus_options;
        options.tcp = m_tcp->GetValue();
        options.address = Text(*m_address);
        options.port = static_cast<std::uint16_t>(m_port->GetValue());
        options.rtu = m_rtu->GetValue();
        options.serial_device = Text(*m_device);
        options.baud = m_baud->GetValue();
        options.parity = static_cast<modbus::SerialParity>(m_parity->GetSelection());
        options.stop_bits = m_stopBits->GetValue();
        m_workspace.modbus_auto_start = m_auto->GetValue();
    }

    void SetRegister()
    {
        const auto text = Text(*m_value);
        const auto kind = m_kind->GetSelection();
        const bool wide = kind >= 2 && kind <= 4;
        const auto address = RegisterAddress();
        if(wide && (address == 65535 || Table() <= modbus::SlaveTable::DiscreteInput))
            throw std::invalid_argument("A 32-bit value needs two consecutive register addresses.");
        std::uint32_t raw = 0;
        switch(kind)
        {
        case 0: raw = ReadValue<std::uint16_t>(text); break;
        case 1: raw = static_cast<std::uint16_t>(ReadValue<std::int16_t>(text)); break;
        case 2: raw = ReadValue<std::uint32_t>(text); break;
        case 3: raw = static_cast<std::uint32_t>(ReadValue<std::int32_t>(text)); break;
        case 4: raw = std::bit_cast<std::uint32_t>(ReadValue<float>(text)); break;
        case 5: raw = ReadValue<std::uint16_t>(text); break;
        }
        if(kind == 5 && raw > 1)
            throw std::invalid_argument("A Boolean value is 0 or 1.");
        const auto words = EncodeModbusRegister32(raw, ModbusRegisterByteOrder::BigEndian);
        const std::array rows{modbus::SlaveRegister{Unit(), Table(), address, wide ? words[0] : words[1]},
            modbus::SlaveRegister{Unit(), Table(), static_cast<std::uint16_t>(address + 1), words[1]}};
        m_workspace.map.Set(std::span(rows).first(wide ? 2 : 1));
        Update();
    }

    void TransferMap(bool import)
    {
        wxFileDialog dialog(this, import ? "Import Modbus register map" : "Export Modbus register map", {}, {},
            "JSON files (*.json)|*.json",
            import ? wxFD_OPEN | wxFD_FILE_MUST_EXIST : wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if(dialog.ShowModal() != wxID_OK)
            return;
        if(import && wxMessageBox("Replace the current Modbus register map?", "Import register map",
            wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES)
            return;
        if(import)
            m_workspace.ImportRegisters(Path(dialog.GetPath()));
        else
            m_workspace.ExportRegisters(Path(dialog.GetPath()));
        Update();
    }

    Workspace& m_workspace;
    wxButton *m_start, *m_stop;
    wxCheckBox *m_auto, *m_tcp, *m_rtu;
    wxTextCtrl *m_address, *m_device, *m_value, *m_log;
    wxSpinCtrl *m_port, *m_baud, *m_stopBits, *m_unit, *m_first, *m_registerAddress;
    wxChoice *m_parity, *m_table, *m_kind;
    wxStaticText* m_status;
    wxListCtrl* m_registers;
    std::vector<modbus::SlaveRegister> m_shown;
    std::vector<modbus::SlaveRequest> m_requests;
};

class BrokerPage final : public wxScrolledWindow
{
public:
    BrokerPage(wxWindow* parent, Workspace& workspace) : wxScrolledWindow(parent), m_workspace(workspace)
    {
        const auto& options = workspace.broker_options;
        auto& layout = PageLayout(*this);
        auto& commands = Row(layout);
        m_start = Button(this, commands, "Start", [this]
        {
            ReadOptions();
            m_workspace.StartBroker();
            Update();
        });
        m_stop = Button(this, commands, "Stop", [this]
        {
            m_workspace.broker.RequestStop();
            m_workspace.broker_error.clear();
            Update();
        });
        m_auto = Check(this, commands, "Start with WindowsHelper", workspace.broker_auto_start);
        Button(this, commands, "Save settings", [this]
        {
            ReadOptions();
            m_workspace.Save();
        });
        auto& access = Row(layout);
        m_address = Field(this, access, "Bind address", Wx(options.address), 145);
        m_anonymous = Check(this, access, "Allow anonymous on loopback", options.anonymous);
        m_persist = Check(this, access, "Persist sessions and retained messages", options.persistence);

        auto& listeners = Row(layout);
        constexpr std::array names{"TCP", "TLS", "WebSocket", "Secure WebSocket"};
        for(std::size_t i = 0; i < m_ports.size(); ++i)
        {
            unsigned port = 0;
            for(const auto& listener : options.listeners)
                if(listener.tls == (i % 2 != 0) && listener.websockets == (i >= 2))
                    port = listener.port;
            m_ports[i] = Spin(this, listeners, names[i], 0, 65535, port, 67);
        }
        Label(this, listeners, "0 disables");
        auto& limits = Row(layout);
        m_clients = Spin(this, limits, "Clients per listener", 1, 65535, options.max_connections);
        m_packet = Spin(this, limits, "Packet bytes", 20, 268435455, options.max_packet_size, 110);
        m_queued = Spin(this, limits, "Queued per client", 1, 100000, options.max_queued_messages, 85);

        const auto add_file = [&](const wxString& label, const std::filesystem::path& path)
        {
            auto& row = Row(layout);
            auto* field = Field(this, row, label, PathText(path));
            auto* browse = Button(this, row, L"Browse\u2026", [this, field, label]
            {
                wxFileDialog dialog(this, label, {}, {}, "All files (*.*)|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
                if(dialog.ShowModal() == wxID_OK)
                    field->SetValue(dialog.GetPath());
            });
            m_fileControls.push_back(field);
            m_fileControls.push_back(browse);
            return field;
        };
        m_executable = add_file("Mosquitto executable", options.executable);
        m_executable->SetHint("Use the packaged broker");
        m_password = add_file("Password file", options.password_file);
        m_acl = add_file("Topic ACL file", options.acl_file);
        m_cert = add_file("TLS certificate", options.certificate);
        m_key = add_file("TLS private key", options.private_key);
        m_status = new wxStaticText(this, wxID_ANY, "");
        layout.Add(m_status, 0, wxEXPAND | wxBOTTOM, 6);
        m_counts = new wxStaticText(this, wxID_ANY, "");
        layout.Add(m_counts, 0, wxEXPAND | wxBOTTOM, 6);
        m_log = LogField(this, layout, "Broker log", 110);
        FitInside();
        Update();
    }

    void Update()
    {
        const auto status = m_workspace.broker.Status();
        const auto& error = m_workspace.broker_error.empty() ? status.error : m_workspace.broker_error;
        wxString message;
        switch(status.state)
        {
        case mqtt::BrokerState::Stopped: message = "Stopped"; break;
        case mqtt::BrokerState::Starting: message = "Starting"; break;
        case mqtt::BrokerState::Running: message = "Running"; break;
        case mqtt::BrokerState::Stopping: message = "Stopping"; break;
        case mqtt::BrokerState::Error: message = "Error"; break;
        }
        if(!error.empty())
            message = "Could not run. " + Wx(error);
        else if(!m_workspace.config_error.empty())
            message += "   " + Wx(m_workspace.config_error);
        UpdateLabel(*m_status, message);
        UpdateLabel(*m_counts, wxString::Format("Connections accepted %llu   Publishes received %llu   Publishes sent %llu",
            static_cast<unsigned long long>(status.connections), static_cast<unsigned long long>(status.publishes_received),
            static_cast<unsigned long long>(status.publishes_sent)));
        const bool stoppable = status.state == mqtt::BrokerState::Starting || status.state == mqtt::BrokerState::Running;
        const bool active = stoppable || status.state == mqtt::BrokerState::Stopping;
        m_start->Enable(!active);
        m_stop->Enable(stoppable);
        const std::array<wxWindow*, 6> settings{m_address, m_anonymous, m_persist, m_clients, m_packet, m_queued};
        for(auto* field : settings)
            field->Enable(!active);
        for(auto* port : m_ports)
            port->Enable(!active);
        for(auto* field : m_fileControls)
            field->Enable(!active);
        if(status.log != m_lines)
        {
            m_lines = status.log;
            wxString log;
            for(const auto& line : m_lines)
                log += Wx(line) + "\n";
            SetLog(*m_log, log);
        }
    }

private:
    void ReadOptions()
    {
        auto options = m_workspace.broker_options;
        options.address = Text(*m_address);
        options.anonymous = m_anonymous->GetValue();
        options.persistence = m_persist->GetValue();
        options.listeners.clear();
        for(std::size_t i = 0; i < m_ports.size(); ++i)
            if(const auto port = m_ports[i]->GetValue(); port != 0)
                options.listeners.push_back({static_cast<std::uint16_t>(port), i >= 2, i % 2 != 0});
        options.max_connections = m_clients->GetValue();
        options.max_packet_size = m_packet->GetValue();
        options.max_queued_messages = m_queued->GetValue();
        options.executable = Path(m_executable->GetValue());
        options.password_file = Path(m_password->GetValue());
        options.acl_file = Path(m_acl->GetValue());
        options.certificate = Path(m_cert->GetValue());
        options.private_key = Path(m_key->GetValue());
        m_workspace.broker_options = std::move(options);
        m_workspace.broker_auto_start = m_auto->GetValue();
    }

    Workspace& m_workspace;
    wxButton *m_start, *m_stop;
    wxCheckBox *m_auto, *m_anonymous, *m_persist;
    wxTextCtrl *m_address, *m_executable, *m_password, *m_acl, *m_cert, *m_key, *m_log;
    wxSpinCtrl *m_clients, *m_packet, *m_queued;
    std::array<wxSpinCtrl*, 4> m_ports;
    std::vector<wxWindow*> m_fileControls;
    wxStaticText *m_status, *m_counts;
    std::deque<std::string> m_lines;
};

Panel::Panel(wxWindow* parent, Workspace& workspace, const wxSize& size)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, size)
{
    auto* tabs = new wxNotebook(this, wxID_ANY);
    m_modbus = new ModbusPage(tabs, workspace);
    m_broker = new BrokerPage(tabs, workspace);
    tabs->AddPage(m_modbus, "Modbus Slave");
    tabs->AddPage(m_broker, "MQTT Broker");
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(tabs, 1, wxEXPAND);
    SetSizer(layout);
}

void Panel::On10MsTimer()
{
    const auto now = std::chrono::steady_clock::now();
    if(now < m_nextRefresh)
        return;
    m_nextRefresh = now + std::chrono::milliseconds(250);
    m_modbus->Update();
    m_broker->Update();
}
}
