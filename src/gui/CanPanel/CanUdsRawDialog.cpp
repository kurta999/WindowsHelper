#include "pch.hpp"
#include "UdsRawScript.hpp"
#include "utils/InterruptibleSleep.hpp"

wxBEGIN_EVENT_TABLE(CanUdsRawDialog, wxDialog)
EVT_BUTTON(wxID_APPLY, CanUdsRawDialog::OnApply)
wxEND_EVENT_TABLE()

CanUdsRawDialog::CanUdsRawDialog(wxWindow* parent, CanEntryHandler& handler)
    : wxDialog(parent, wxID_ANY, "CAN UDS Raw", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      m_Handler(handler)
{
    sizerTop = new wxBoxSizer(wxVERTICAL);
    wxStaticBoxSizer* sizerMsgs_sender = new wxStaticBoxSizer(wxVERTICAL, this, "&Send");
    wxBoxSizer* h_sizer_0 = new wxBoxSizer(wxHORIZONTAL);
    h_sizer_0->Add(new wxStaticText(this, wxID_ANY, "Sender FrameID:"));
    m_SenderId = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(75, 25));
    h_sizer_0->Add(m_SenderId);
    sizerMsgs_sender->AddSpacer(5);

    h_sizer_0->Add(new wxStaticText(this, wxID_ANY, "Receiver FrameID:"));
    m_ReceiverId = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(75, 25));
    h_sizer_0->Add(m_ReceiverId);

    h_sizer_0->Add(new wxStaticText(this, wxID_ANY, "Frame delay:"));
    m_DelayBetweenFrames = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(75, 25));
    m_DelayBetweenFrames->SetToolTip("Delay between sending frames [ms]");
    h_sizer_0->Add(m_DelayBetweenFrames);

    h_sizer_0->Add(new wxStaticText(this, wxID_ANY, "Recv delay:"));
    m_RecvDelayFrames = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(75, 25));
    m_RecvDelayFrames->SetToolTip("Maximum waiting time for response [ms]");
    h_sizer_0->Add(m_RecvDelayFrames);
    sizerMsgs_sender->Add(h_sizer_0);

    sizerMsgs_sender->AddSpacer(10);

    wxBoxSizer* h_sizer = new wxBoxSizer(wxHORIZONTAL);

    m_ReadDid = new wxButton(this, wxID_ANY, "Read DID", wxDefaultPosition, wxDefaultSize);
    m_ReadDid->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
        {
            m_DataToSend->SetValue("10 03\r\n22 4000");
        });
    h_sizer->Add(m_ReadDid);

    m_WriteDid = new wxButton(this, wxID_ANY, "Write DID", wxDefaultPosition, wxDefaultSize);
    h_sizer->Add(m_WriteDid);
    m_WriteDid->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
        {
            m_DataToSend->SetValue("10 03\r\n2E 4000 0C\r\nDELAY 10\r\n22 4000");
        });

    m_EcuReset = new wxButton(this, wxID_ANY, "ECU Reset", wxDefaultPosition, wxDefaultSize);
    h_sizer->Add(m_EcuReset);
    m_EcuReset->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
        {
            m_DataToSend->SetValue("10 02");
        });

    m_Clear = new wxButton(this, wxID_ANY, "Clear", wxDefaultPosition, wxDefaultSize);
    m_Clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
        {
            CancelSequence();
            m_SendBtn->Enable();
            m_DataToSend->SetValue("");
            m_DataRecv->SetValue("");
        });

    h_sizer->Add(m_Clear);
    sizerMsgs_sender->Add(h_sizer);

    sizerMsgs_sender->AddSpacer(10);

    wxStaticText* data_to_send_text = new wxStaticText(this, wxID_ANY, "UDS Data to send:");
    data_to_send_text->SetToolTip("10 - Diagnostic Session Control\n11 - ECU Reset\n3E - Tester present\n22 - Read Data By Identifier\n23 - Read Memory By Address\n\
24 - Read Scaling Data By Identifier\n2A - Read Data By Identifier Periodic\n2E - Write Data By Identifier\n3D - Write Memory By Address\n14 - Delete all DTC\n\
19 - Read DTC Information");

    sizerMsgs_sender->Add(data_to_send_text);
    m_DataToSend = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(250, 100), wxTE_MULTILINE);
    sizerMsgs_sender->Add(m_DataToSend, 1, wxLEFT | wxEXPAND, 0);

    wxBoxSizer* h_sizer_3 = new wxBoxSizer(wxHORIZONTAL);
    m_SendBtn = new wxButton(this, wxID_ANY, "Send", wxDefaultPosition, wxDefaultSize);
    m_SendBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&)
        {
            HandleFrameSending();
        });

    h_sizer_3->AddStretchSpacer();
    h_sizer_3->Add(m_SendBtn);
    sizerMsgs_sender->Add(h_sizer_3);

    sizerTop->Add(sizerMsgs_sender, wxSizerFlags(1).Expand().Border());

    wxStaticBoxSizer* sizerMsgs_recv = new wxStaticBoxSizer(wxVERTICAL, this, "&Receive");
    wxStaticText* data_to_recv_text = new wxStaticText(this, wxID_ANY, "UDS Response:");
    data_to_recv_text->SetToolTip("11 - serviceNotSupported\n12 - subFunctionNotSupported\n14 - responseTooLong\n21 - busyRepeatReques\n22 - conditionsNotCorrect\n\
31 - requestOutOfRange\n33 - securityAccessDenied\n78 - ResponsePending\n7E - subFunctionNotSupportedInActiveSession\n7F -serviceNotSupportedInActiveSession");

    sizerMsgs_recv->Add(data_to_recv_text);
    m_DataRecv = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(250, 100), wxTE_MULTILINE);
    sizerMsgs_recv->Add(m_DataRecv, 1, wxLEFT | wxEXPAND, 0);
    sizerTop->Add(sizerMsgs_recv, wxSizerFlags(1).Expand().Border());

    // finally buttons to show the resulting message box and close this dialog
    sizerTop->Add(CreateStdDialogButtonSizer(wxCLOSE), wxSizerFlags().Right().Border()); /* wxOK */

    sizerTop->SetMinSize(wxSize(640, 480));
    SetAutoLayout(true);
    SetSizer(sizerTop);
    sizerTop->Fit(this);
    sizerTop->SetSizeHints(this);
    CentreOnScreen();
}

CanUdsRawDialog::~CanUdsRawDialog()
{
    CancelSequence();
}

void CanUdsRawDialog::ShowDialog()
{
    if(m_LastUdsSenderId == 0)
    {
        m_LastUdsSenderId = m_Handler.GetDefaultEcuId();
        m_LastUdsReceiverId = m_Handler.GetIsoTpResponseFrameId();
        m_LastDelayBetweenFrames = 100;
        m_LastRecvWaitingTime = 350;
        m_LastUdsInput.clear();
    }

    m_IsApplyClicked = false;
    m_SenderId->SetValue(wxString::Format("%X", m_LastUdsSenderId));
    m_ReceiverId->SetValue(wxString::Format("%X", m_LastUdsReceiverId));
    m_DelayBetweenFrames->SetValue(wxString::Format("%d", m_LastDelayBetweenFrames));
    m_RecvDelayFrames->SetValue(wxString::Format("%d", m_LastRecvWaitingTime));
    m_DataRecv->SetValue("");
    m_SendBtn->Enable();
    ShowModal();
    CancelSequence();
}

/* These four were the same ten-line try/catch shell around std::stoi, one per
   field, each falling back to 0 when the user typed something that would not
   parse. utils::ParseOr is that shell. */
uint32_t CanUdsRawDialog::GetSenderId()
{
    return utils::ParseOr<uint32_t>(m_SenderId->GetValue().ToStdString(), 0, utils::ParseMode::Whole, 16);
}

uint32_t CanUdsRawDialog::GetReceiverId()
{
    return utils::ParseOr<uint32_t>(m_ReceiverId->GetValue().ToStdString(), 0, utils::ParseMode::Whole, 16);
}

uint32_t CanUdsRawDialog::GetDelayBetweenFrames()
{
    return utils::ParseOr<uint32_t>(m_DelayBetweenFrames->GetValue().ToStdString(), 0);
}

uint32_t CanUdsRawDialog::GetWaitingTimeForFrames()
{
    return utils::ParseOr<uint32_t>(m_RecvDelayFrames->GetValue().ToStdString(), 0);
}

std::string CanUdsRawDialog::GetSentData()
{
    return m_DataToSend->GetValue().ToStdString();
}

void CanUdsRawDialog::OnApply(wxCommandEvent& WXUNUSED(event))
{
    m_IsApplyClicked = true;
    Close();
}

void CanUdsRawDialog::CancelSequence()
{
    ++m_sequenceId;
    m_worker = {};
}

void CanUdsRawDialog::HandleFrameSending()
{
    if(m_worker.joinable())
        return;

    m_LastUdsSenderId = GetSenderId();
    m_LastUdsReceiverId = GetReceiverId();
    m_LastUdsInput = GetSentData();
    m_LastDelayBetweenFrames = GetDelayBetweenFrames();
    m_LastRecvWaitingTime = GetWaitingTimeForFrames();

    const auto sequence = ++m_sequenceId;
    m_SendBtn->Disable();
    m_worker = std::jthread([this, sequence, text = m_LastUdsInput,
        sender = m_LastUdsSenderId, receiver = m_LastUdsReceiverId,
        frame_delay = std::chrono::milliseconds(m_LastDelayBetweenFrames),
        response_wait = std::chrono::milliseconds(m_LastRecvWaitingTime)](std::stop_token stop)
    {
        const auto previous_addresses = m_Handler.ExchangeIsoTpAddresses({ sender, receiver });
        std::string response;
        bool completed = false;
        try
        {
            const auto script = uds_raw::Parse(text, MAX_ISOTP_FRAME_LEN);
            for(const auto& skipped : script.skipped)
                LOG(LogLevel::Warning, "Skipping ISO-TP input '{}': {}", skipped.line, skipped.reason);

            m_Handler.ClearUdsRawFrames();
            std::mutex wait_mutex;
            std::condition_variable_any wait_condition;
            completed = uds_raw::Run(script, frame_delay, response_wait, stop,
                [&](std::span<const std::uint8_t> payload)
                {
                    LOG(LogLevel::Notification, "Sending ISO-TP frame {:X}, response ID {:X}, length {}",
                        sender, receiver, payload.size());
                    return m_Handler.SendIsoTpFrameAndWait(sender, payload, stop);
                },
                [&](std::chrono::milliseconds delay)
                {
                    utils::InterruptibleSleep(wait_condition, wait_mutex, stop, delay);
                });

            for(const auto& frame : m_Handler.TakeUdsRawFrames())
            {
                std::string hex;
                utils::ConvertHexBufferToString(frame.data(), frame.size(), hex);
                response += hex + "\r\n";
            }
        }
        catch(const std::exception& error)
        {
            LOG(LogLevel::Error, "UDS sequence failed: {}", error.what());
            completed = false;
        }
        (void)m_Handler.ExchangeIsoTpAddresses(previous_addresses);
        if(stop.stop_requested())
            return;

        CallAfter([this, sequence, response = std::move(response), completed]
        {
            if(sequence != m_sequenceId)
                return;
            m_worker = {};
            m_DataRecv->SetValue(wxString::FromUTF8(response));
            if(!completed)
                m_DataRecv->AppendText("ISO-TP transmission failed.\n");
            m_SendBtn->Enable();
        });
    });
}
