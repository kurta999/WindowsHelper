#include "pch.hpp"
#include "platform/KeyboardInput.hpp"

#include "SettingsDialog.hpp"
#include "CorsairLightingPanel.hpp"
#include "RazerMousePanel.hpp"

#include <wx/apptrait.h>
#include <wx/iconbndl.h>
#include <wx/stdpaths.h>

namespace
{
	constexpr auto MqttClientIcon = R"svg(
		<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">
			<path d="M2 5a9 9 0 0 1 12 0M4 8a6 6 0 0 1 8 0M6 11a3 3 0 0 1 4 0"
				fill="none" stroke="#2864B5" stroke-width="1.6" stroke-linecap="round"/>
			<circle cx="8" cy="13.5" r="1.2" fill="#2864B5"/>
		</svg>)svg";

	constexpr auto ProtocolServersIcon = R"svg(
		<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">
			<rect x="1.5" y="2" width="13" height="5" rx="1.3" fill="#177A78"/>
			<rect x="1.5" y="9" width="13" height="5" rx="1.3" fill="#177A78"/>
			<circle cx="4.3" cy="4.5" r="0.9" fill="#D0FFEA"/>
			<circle cx="4.3" cy="11.5" r="0.9" fill="#D0FFEA"/>
			<path d="M8 4.5h4M8 11.5h4" stroke="#BAEDE5" stroke-width="1.2" stroke-linecap="round"/>
		</svg>)svg";

#ifdef _WIN32
	constexpr auto KeyboardRgbIcon = R"svg(
		<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">
			<rect x="1" y="3" width="14" height="10" rx="2" fill="#334155"/>
			<path d="M4 6h1m-1 2.5h1" stroke="#F6A4D9" stroke-width="1.4" stroke-linecap="round"/>
			<path d="M7.5 6h1m-1 2.5h1" stroke="#C4B5FD" stroke-width="1.4" stroke-linecap="round"/>
			<path d="M11 6h1m-1 2.5h1" stroke="#84E7C0" stroke-width="1.4" stroke-linecap="round"/>
			<path d="M5.5 11h5" stroke="#E2E8F0" stroke-width="1.2" stroke-linecap="round"/>
		</svg>)svg";

	constexpr auto RazerMouseIcon = R"svg(
		<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">
			<rect x="3.5" y="1" width="9" height="14" rx="4.5" fill="#26834E"/>
			<path d="M4 7.5h8" stroke="#A8EDBA" stroke-width="1"/>
			<path d="M8 3.2v2.4" stroke="#E8FFEB" stroke-width="1.5" stroke-linecap="round"/>
		</svg>)svg";
#endif

	wxBitmapBundle TabIcon([[maybe_unused]] const char* svg, [[maybe_unused]] const wxArtID& fallback)
	{
#ifdef wxHAS_SVG
		return wxBitmapBundle::FromSVG(svg, wxSize(16, 16));
#else
		return wxArtProvider::GetBitmapBundle(fallback, wxART_OTHER, wxSize(16, 16));
#endif
	}
}

MyFrame::~MyFrame()
{
	m_10msTimer.Stop();
	m_100msTimer.Stop();
	tray.reset();
#ifdef _WIN32
	if(m_RazerMouse)
		m_RazerMouse->StopButtonInput();
	m_RazerMouse = nullptr;
#endif
	if(auto* sensors = Sensors::TryGet(); sensors != nullptr && main_panel != nullptr)
		sensors->RemoveObserver(main_panel);

	/* Before the children go: the view the logger points at is one of them. */
	if(auto* logger = Logger::TryGet(); logger != nullptr && log_panel != nullptr)
		logger->SetLogHelper(nullptr);
	m_mgr.UnInit();  /* deinitialize the frame manager */
}

#ifdef _WIN32
WXLRESULT MyFrame::MSWWindowProc(WXUINT message, WXWPARAM wParam, WXLPARAM lParam)
{
	if(message == WM_INPUT && m_RazerMouse)
		m_RazerMouse->HandleButtonInput(reinterpret_cast<void*>(lParam));
	return wxFrame::MSWWindowProc(message, wParam, lParam);
}
#endif
/* commitid.h is generated into src/, which only the CMake include path
   carries; MainFrameAccess.hpp sits next to this file and belongs outside the
   switch - leaving it inside broke the MSBuild build with C3861. */
#ifdef WINDOWSHELPER_CMAKE_BUILD
#include "commitid.h"
#else
#include "../commitid.h"
#endif

#include "MainFrameAccess.hpp"
#include <lodepng.h>

#define HOTKEY_ID_TERMINAL 0x3000		/* any value between 0 and 0xBFFF */
//#define HOTKEY_ID_NUM_LOCK 0x3001		/* any value between 0 and 0xBFFF */

wxBEGIN_EVENT_TABLE(MyFrame, wxFrame)
EVT_MENU(ID_Help, MyFrame::OnHelp)
EVT_MENU(ID_About, MyFrame::OnAbout)
EVT_MENU(ID_Quit, MyFrame::OnQuit)
EVT_MENU(ID_CmdExecutorSave, MyFrame::OnSaveCmdExecutor)
EVT_MENU(ID_BsecSaveCache, MyFrame::OnSaveBsecCache)
EVT_MENU(ID_SaveEverything, MyFrame::OnSaveEverything)
EVT_MENU(ID_EditSettings, MyFrame::OnEditSettings)
EVT_MENU(ID_ReloadSettings, MyFrame::OnReloadSettings)
EVT_SIZE(MyFrame::OnSize)
EVT_CLOSE(MyFrame::OnClose)
//EVT_CHAR_HOOK(MyFrame::OnKeyDown)
#ifdef _WIN32
EVT_HOTKEY(HOTKEY_ID_TERMINAL, MyFrame::OnHotkey)
#endif
//EVT_HOTKEY(HOTKEY_ID_NUM_LOCK, MyFrame::OnHotkey)  /* Numlock toggling doesn't work in this way */
wxEND_EVENT_TABLE()

void MyFrame::OnHelp(wxCommandEvent&)
{
	wxMessageBox("This is a personal project for myself to improve my daily computer usage, particularly with programming and testing\n\
I've implemented things what I really needed to be more productive and accomplish things faster\n\
It's open source, because why not, maybe somebody will benefit from it one day.", "Help");
}

void MyFrame::OnAbout(wxCommandEvent&)
{
	wxString platform = (sizeof(void*) == 4 ? " x86" : " x64");
	std::string wxwidgets_version = std::format("{}.{}.{}", wxMAJOR_VERSION, wxMINOR_VERSION, wxRELEASE_NUMBER);
	wxMessageBox(wxString("WindowsHelper") + platform + " v" + COMMIT_TAG + " (" + COMMIT_ID + ")" + "\n\n"
"MIT License\n\
\n\
Copyright (c) 2021 - 2025 Attila Kiss \"kurta999\" <nmsstulaj@gmail.com>\n\
\n\
Permission is hereby granted, free of charge, to any person obtaining a copy\n\
of this software and associated documentation files (the \"Software\"), to deal\n\
in the Software without restriction, including without limitation the rights\n\
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n\
copies of the Software, and to permit persons to whom the Software is\n\
furnished to do so, subject to the following conditions:\n\
\n\
The above copyright notice and this permission notice shall be included in all\n\
copies or substantial portions of the Software.\n\
\n\
THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n\
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n\
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n\
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n\
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n\
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n\
SOFTWARE." + "\n\nUsed 3rd party libraries:\n"
"SQLite: " + SQLITE_VERSION + "\n" +
"wxWidgets: " + wxwidgets_version + "\n" +
"boost: " + BOOST_LIB_VERSION + "\n" +
"lodepng: " + LODEPNG_VERSION_STRING + "\n" +
#ifdef USE_HIDAPI
"HIDAPI: " + HID_API_VERSION_STR + "\n" +
#endif
//"opencv: " + CV_VERSION + "\n" +
"Build info:\n" +
"Compiler: " + BOOST_COMPILER + "\n"
"Built on: " + __TIMESTAMP__, "OK");
}

void MyFrame::OnQuit(wxCommandEvent&)
{
	wxExit();
}

void MyFrame::OnClose(wxCloseEvent&)
{
	if(m_Settings.minimize_on_exit)
		Hide();
	else
		wxExit();
}

void MyFrame::OnKeyDown(wxKeyEvent&)
{
	LOG(LogLevel::Notification, "OnKeyDown");
}

void MyFrame::OnHotkey(wxKeyEvent& evt)
{
	if(evt.GetId() == HOTKEY_ID_TERMINAL)
	{
		TerminalHotkey::Get()->Process();
	}
}

void MyFrame::OnSize(wxSizeEvent& event)
{
	/* Was twenty-two hand-written SetSize lines naming every panel - and
	   reaching two levels into the notebook ones - which meant a new page had
	   to be added here too, and one (Backups) never was. CreatePage registers
	   each page as it is built; a panel that needs more than SetSize
	   implements OnFrameResized. The old code was also guarded on main_panel,
	   so disabling the Main page silently stopped every other page from
	   resizing; the guard is now "any page exists". */
	const wxSize size = event.GetSize();
	if(!m_resizeTargets.empty())
	{
		ctrl->Freeze();
		ctrl->SetSize(size);
		ctrl->Thaw();

		for(const auto& resize : m_resizeTargets)
			resize(size);
	}
	event.Skip(true);
}


void MyFrame::OnSaveCmdExecutor(wxCommandEvent&)
{
	std::chrono::steady_clock::time_point t1 = std::chrono::steady_clock::now();
	std::unique_ptr<CmdExecutor>& cmd = wxGetApp().cmd_executor;
	bool ret = cmd->Save();
	if(ret)
	{
		std::chrono::steady_clock::time_point t2 = std::chrono::steady_clock::now();
		int64_t dif = std::chrono::duration_cast<std::chrono::nanoseconds>(t2 - t1).count();

		char work_dir[1024] = {};
#ifdef _WIN32
		GetCurrentDirectoryA(sizeof(work_dir) - 1, work_dir);
#endif
		PostAppNotification(FileSavedNotification{SavedFileKind::Commands, dif,
			std::string(work_dir) + "\\Cmds.xml"});
	}
}

void MyFrame::OnSaveBsecCache(wxCommandEvent&)
{
	std::unique_ptr<CmdExecutor>& cmd = wxGetApp().cmd_executor;
	cmd->Save();
}

void MyFrame::OnSaveEverything(wxCommandEvent&)
{
	m_Settings.SaveFile(false);
	MyApp& app = wxGetApp();
	if(auto* can = app.GetCanPlugin())
		can->SaveFiles();

	std::unique_ptr<CmdExecutor>& cmd_executor = app.cmd_executor;
	if(cmd_executor)
		cmd_executor->Save();

	PostAppNotification(SimpleNotification{SimpleNotificationKind::EverythingSaved});
}

void MyFrame::AddPluginPage(PluginPage page, const char* title, const PageIcon& icon)
{
	m_pendingPages.push_back({page.window, title, icon});
	const wxWeakRef<wxWindow> window(page.window);
	if(page.tick)
		m_tick10ms.Register([window, tick = page.tick]
		{
			if(window)
				tick(*window.get());
		});
	m_resizeTargets.push_back([window, resize = page.resize](const wxSize& size)
	{
		if(window)
			resize(*window.get(), size);
	});
}

void MyFrame::OnEditSettings(wxCommandEvent& WXUNUSED(event))
{
	SettingsDialog dialog(this);
	if(!dialog.IsReady() || dialog.ShowModal() != wxID_OK)
		return;

	m_Settings.LoadFile();
	SelectDefaultPage();
	PostNotification(SimpleNotification{SimpleNotificationKind::SettingsSaved});
}

void MyFrame::OnReloadSettings(wxCommandEvent& WXUNUSED(event))
{
	m_Settings.LoadFile();
	SelectDefaultPage();
	SetStatusText("Settings reloaded from settings.ini");
	LOG(LogLevel::Normal, "Settings reloaded from settings.ini");
}

void MyFrame::On10msTimer(wxTimerEvent&)
{
	m_tick10ms.TickAll();
}

void MyFrame::On100msTimer(wxTimerEvent&)
{
	m_tick100ms.TickAll();
}

// !\brief What the frame drives that ran before the panels did.
//
// Panels register themselves in CreatePage, so the frame's own work is split
// around that call to keep the original tick order: numlock and the 100 ms
// housekeeping ran before every panel, and only Logger::Tick ran after.
void MyFrame::RegisterLeadingFrameTicks()
{
	m_tick10ms.Register([this] { HandleAlwaysOnNumlock(); });

	m_tick100ms.Register([this] { HandleDebugPanelUpdate(); });
	m_tick100ms.Register([this]
	{
		m_AntiLock.Process();
		m_AntiLock.ProcessPause();
	});
	m_tick100ms.Register([this] { HandleNotifications(); });
	m_tick100ms.Register([this] { backup_progress.Tick(); });
	m_tick100ms.Register([this] { HandleCryptoPriceUpdate(); });
}

// !\brief What the frame drives after every panel has ticked.
void MyFrame::RegisterTrailingFrameTicks()
{
	m_tick10ms.Register([] { Logger::Get()->Tick(); });
}

void MyFrame::HandleDebugPanelUpdate()
{
	int sel = ctrl->GetSelection();
#ifdef _WIN32
	HWND foreground = GetForegroundWindow();
#else
	bool foreground = true;
#endif
	if((sel == ctrl->FindPage(debug_panel)) && foreground)
	{
		if(debug_panel)
			debug_panel->HandleUpdate();
	}
}

void MyFrame::HandleAlwaysOnNumlock()
{
#ifdef _WIN32
	/* The frame decides (a setting and a wx key-state read); pressing the key
	   is the desktop's business. WXK_NUMLOCK asserts on linux, hence the
	   guard around the whole decision. */
	if(m_Settings.always_on_numlock && !wxGetKeyState(WXK_NUMLOCK))
		platform::TapNumlock();
#endif
}

void MyFrame::HandleCryptoPriceUpdate()
{
	/* The page that shows the prices asks for them. The frame used to fetch
	   all four and hand them over, which meant it knew the shape of a coin
	   price as well as owning the clock. */
	if(main_panel)
		main_panel->RefreshCryptoPrices();
}

void MyFrame::RegisterTerminalHotkey(int vkey [[maybe_unused]])
{
#ifdef _WIN32
	wxWindow::UnregisterHotKey(HOTKEY_ID_TERMINAL);
	if(vkey != 0xFFFF)  /* Register hotkey only if specified key is valid */
	{
		bool ret = wxWindow::RegisterHotKey(HOTKEY_ID_TERMINAL, wxMOD_NONE, vkey);
		if(!ret)
			LOG(LogLevel::Error, "Failed to register terminal hotkey!");
	}
#endif
}

void MyFrame::ToggleForegroundVisibility()
{
	bool is_iconized = IsIconized();
	bool is_shown = IsShown();
	if(is_iconized)
	{
		Iconize(false);
		SetFocus();
		Raise();
		Show(true);
	}
	else
	{
		Show(!is_shown);
	}

	if(is_shown)
		Raise();
}

void MyFrame::SelectDefaultPage()
{
	const auto page_count = ctrl->GetPageCount();
	if(page_count == 0)
		return;

	if(m_Settings.default_page)
	{
		ctrl->SetSelection(std::min<std::size_t>(*m_Settings.default_page, page_count - 1));
		return;
	}

	const auto time_tracker_page = timesheet_panel ? ctrl->FindPage(timesheet_panel) : wxNOT_FOUND;
	ctrl->SetSelection(time_tracker_page == wxNOT_FOUND ? 0 : time_tracker_page);
}

void MyFrame::SetIconTooltip(const wxString& str [[maybe_unused]])
{
#ifdef _WIN32
	if(m_trayIcon.IsOk() && !tray->SetIcon(m_trayIcon, str))
	{
		LOG(LogLevel::Error, "Could not set tray icon.");
	}
#endif
}

MyFrame::MyFrame(const wxString& title, AntiLock& anti_lock, PrintScreenSaver& screenshots,
	DirectoryBackup& backups, Settings& settings)
	: wxFrame(NULL, wxID_ANY, title), m_AntiLock(anti_lock), m_Screenshots(screenshots),
	  m_Backups(backups), m_Settings(settings), backup_progress(this, backups)
{
	MyApp& app = wxGetApp();
	CanPlugin* can = app.GetCanPlugin();
	ModbusPlugin* modbus = app.GetModbusPlugin();
	MqttPlugin* mqtt = app.GetMqttPlugin();
	ProtocolServersPlugin* protocol_servers = app.GetProtocolServersPlugin();
	tray = std::make_unique<TrayIcon>(m_AntiLock, m_Screenshots, m_Backups, m_Settings);
	tray->SetMainFrame(this);
#ifdef _WIN32
	const wxIconBundle appIcons(wxS("AAA_WINDOWSHELPER"), ::GetModuleHandleW(nullptr));
	SetIcons(appIcons);
	m_trayIcon = wxBitmapBundle::FromIconBundle(appIcons);
#endif
	SetIconTooltip(wxT("No measurements"));
	
	m_mgr.SetManagedWindow(this);
	SetMinSize(wxSize(800, 600));

	m_mgr.SetFlags(wxAUI_MGR_ALLOW_FLOATING);
	wxMenu* menuFile = new wxMenu;
	menuFile->Append(ID_Quit, "E&xit\tCtrl-E", "Close program")->SetBitmap(wxArtProvider::GetBitmap(wxART_QUIT, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuFile->Append(wxID_OPEN, "&Open file\tCtrl-O", "Open file")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_OPEN, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuFile->Append(wxID_SAVE, "&Save file\tCtrl-S", "Save file")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuFile->Append(wxID_SAVEAS, "&Save file As\tCtrl-S", "Save file As other")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE_AS, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuFile->Append(ID_DestroyAll, "&Destroy all widgets\tCtrl-W", "Destroy all widgets")->SetBitmap(wxArtProvider::GetBitmap(wxART_GO_HOME, wxART_OTHER, FromDIP(wxSize(16, 16))));
	wxMenu* menuCan = new wxMenu;
	menuCan->Append(ID_CanLoadTxList, "&Load TX List", "Load CAN TX List")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_OPEN, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuCan->Append(ID_CanSaveTxList, "&Save TX List", "Save CAN TX List")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuCan->Append(ID_CanLoadRxList, "&Load RX List", "Load CAN RX List")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_OPEN, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuCan->Append(ID_CanSaveRxList, "&Save RX List", "Save CAN RX List")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuCan->Append(ID_CanLoadMapping, "&Load CAN mapping", "Load CAN mapping")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuCan->Append(ID_CanSaveMapping, "&Save CAN mapping", "Save CAN mapping")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));

	/* Six menu items, one page, nothing of the frame's in between. These
	   were six named one-line forwarders plus six event-table rows and six
	   declarations. */
	const auto bind_can_menu = [this, can](int id, CanFileAction action)
	{
		Bind(wxEVT_MENU, [this, can, action](wxCommandEvent&)
		{
			if(can_panel)
				can->RunFileAction(*can_panel.get(), action);
		}, id);
	};
	bind_can_menu(ID_CanLoadTxList, CanFileAction::LoadTx);
	bind_can_menu(ID_CanSaveTxList, CanFileAction::SaveTx);
	bind_can_menu(ID_CanLoadRxList, CanFileAction::LoadRx);
	bind_can_menu(ID_CanSaveRxList, CanFileAction::SaveRx);
	bind_can_menu(ID_CanLoadMapping, CanFileAction::LoadMapping);
	bind_can_menu(ID_CanSaveMapping, CanFileAction::SaveMapping);
	menuCan->Append(ID_CanSaveAll, "&Save all CAN", "Save TX,RX List & CAN mapping")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuCan->Append(ID_CmdExecutorSave, "&Save CMDs", "Save commands from CMD Executor")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuCan->Append(ID_BsecSaveCache, "&Save BSEC", "Save BSEC Cache")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuCan->Append(ID_SaveEverything, "&Save everything", "Save everything (CAN, CmdExecutor, Settings, etc)")->SetBitmap(wxArtProvider::GetBitmap(wxART_FILE_SAVE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	wxMenu* menuSettings = new wxMenu;
	menuSettings->Append(ID_EditSettings, "&Edit settings...\tCtrl-,", "Edit values from settings.ini")->SetBitmap(wxArtProvider::GetBitmap(wxART_HELP_SETTINGS, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuSettings->Append(ID_ReloadSettings, "&Reload from settings.ini", "Discard runtime setting changes and reload settings.ini")->SetBitmap(wxArtProvider::GetBitmap(wxART_REDO, wxART_OTHER, FromDIP(wxSize(16, 16))));
	wxMenu* menuHelp = new wxMenu;
	menuHelp->Append(ID_About, "&About", "Read license")->SetBitmap(wxArtProvider::GetBitmap(wxART_HELP_PAGE, wxART_OTHER, FromDIP(wxSize(16, 16))));
	menuHelp->Append(ID_Help, "&Read help\tCtrl-H", "Read description about this program")->SetBitmap(wxArtProvider::GetBitmap(wxART_HELP, wxART_OTHER, FromDIP(wxSize(16, 16))));
	wxMenuBar* menuBar = new wxMenuBar;
	menuBar->Append(menuFile, "&File");
	menuBar->Append(menuCan, "&Edit");
	menuBar->Append(menuSettings, "&Settings");
	menuBar->Append(menuHelp, "&Help");
	SetMenuBar(menuBar);

	CreateStatusBar();
	wxString platform = (sizeof(void*) == 4 ? "x86" : "x64");
#ifdef DEBUG
	SetStatusText("WindowsHelper " + platform + " v" + COMMIT_TAG + " DEBUG BUILD " + COMMIT_ID);
#else
	SetStatusText("WindowsHelper " + platform + " v" + COMMIT_TAG);
#endif

	SetClientSize(wxSize(m_Settings.window_size.width, m_Settings.window_size.height));

	/* One line per page: construct it, remember its notebook entry, and pick up
	   whichever timer ticks the panel declares. */
	RegisterLeadingFrameTicks();

	UsedPages used_pages = m_Settings.used_pages;

	/* Three pages own a notebook, and each sized it from the configured window
	   less fifty pixels, spelling the same expression out. Once, here. */
	const wxSize notebook_size(m_Settings.window_size.width - 50, m_Settings.window_size.height - 50);

	/* Both wanted twice below: once for the main page's ports and once for
	   the page or observer that follows it. */
	CustomMacro* macros = CustomMacro::Get();
	Sensors* sensors = Sensors::Get();

	if((!can && (used_pages.can() || used_pages.did())) || (!modbus && used_pages.modbus_master())
		|| (!mqtt && used_pages.mqtt_client()))
		used_pages.Enable(settings_schema::Page_Log);
	/* Named rather than positional: thirteen references in a row is a list
	   nobody can check by eye, and two of the same type in the wrong order
	   would compile. */
	main_panel          = CreatePage<MainPanel>(used_pages.main(), "Main Page", wxART_GO_HOME, this,
		MainPanelPorts{
			.crypto_price = *app.crypto_price,
			.path_separator = *app.path_separator,
			.anti_lock = m_AntiLock,
			.screenshots = m_Screenshots,
			.corsair_hid = *app.corsair_hid,
			.can = can,
			.modbus = modbus,
			.mqtt = mqtt,
			.sensors = *sensors,
			.database = *DatabaseLogic::Get(),
			.bsec = *BsecHandler::Get(),
			.settings = m_Settings,
			.server = *Server::Get(),
			.keyboard_port = *SerialPort::Get(),
			.macros = *macros,
		});
	escape_panel        = CreatePage<EscaperPanel>(used_pages.escaper(), "C StrEscape", wxART_LIST_VIEW, this);
	debug_panel         = CreatePage<DebugPanel>(used_pages.debug(), "Debug Page", wxART_HELP, this,
		m_Screenshots, *app.idle_power_saver, *macros);
	file_panel          = CreatePage<FilePanel>(used_pages.file_browser(), "File Browser", wxART_FILE_OPEN, this);
	cmd_panel           = CreatePage<CmdExecutorPanelBase>(used_pages.cmd_executor(), "CMD Executor", wxART_FILE_OPEN, this, *app.cmd_executor, notebook_size);
	if(can && used_pages.can())
	{
		const PluginPage page = can->CreateSenderPage(*this, notebook_size);
		can_panel = page.window;
		AddPluginPage(page, "CAN Sender", wxART_REMOVABLE);
	}
	if(can && used_pages.did())
		AddPluginPage(can->CreateDidPage(*this), "DID", wxART_FIND);
	if(modbus && used_pages.modbus_master())
		AddPluginPage(modbus->CreatePage(*this, notebook_size), "ModbusMaster", wxART_PRINT);
	if(mqtt && used_pages.mqtt_client())
		AddPluginPage(mqtt->CreatePage(*this, notebook_size), "MQTT Client", TabIcon(MqttClientIcon, wxART_GO_FORWARD));
	if(protocol_servers)
		AddPluginPage(protocol_servers->CreatePage(*this, notebook_size), "Protocol Servers", TabIcon(ProtocolServersIcon, wxART_HARDDISK));
	for(int id : {ID_CanLoadTxList, ID_CanSaveTxList, ID_CanLoadRxList, ID_CanSaveRxList,
		ID_CanLoadMapping, ID_CanSaveMapping})
		menuCan->Enable(id, can_panel.get() != nullptr);
	menuCan->Enable(ID_CanSaveAll, can != nullptr);
	Bind(wxEVT_MENU, [can](wxCommandEvent&) { if(can) can->SaveFiles(); }, ID_CanSaveAll);
	alarm_panel         = CreatePage<AlarmPanel>(used_pages.alarm_panel(), "AlarmPanel", wxART_TICK_MARK, this, *app.alarm_entry);
	timesheet_panel     = CreatePage<TimeTrackerPanel>(used_pages.time_tracker(), "Timesheet", wxART_PLUS, this,
		*app.time_tracker, *app.working_days, app.GetTraits()->GetStandardPaths().GetExecutablePath());
	backup_panel        = CreatePage<BackupPanel>(used_pages.backup(), "Backups", wxART_HARDDISK, this, m_Backups);
	Logger* logger = Logger::Get();
	log_panel           = CreatePage<LogPanel>(used_pages.log(), "Log", wxART_TIP, this, *logger);
#ifdef _WIN32
	CreatePage<CorsairLightingPanel>(true, "Keyboard RGB", TabIcon(KeyboardRgbIcon, wxART_LIST_VIEW), this, *app.corsair_lighting,
		app.GetMacroSettings(), [this] { if(main_panel) main_panel->UpdateKeybindings(); });
	m_RazerMouse = app.razer_mouse.get();
	CreatePage<RazerMousePanel>(true, "Razer Mouse", TabIcon(RazerMouseIcon, wxART_HELP_SIDE_PANEL), this, *m_RazerMouse, app.GetMacroSettings());
#endif

	/* The frame wires the view to the logger. The panel used to register
	   itself from its own constructor, which inverted ILogHelper: the port
	   exists so the logger does not have to know what a panel is. */
	if(log_panel)
		logger->SetLogHelper(log_panel);

	if(main_panel)
		sensors->AddObserver(main_panel);

	RegisterTrailingFrameTicks();
	logger->AppendPreinitedEntries();
	
	wxSize client_size = GetClientSize();
	ctrl = new wxAuiNotebook(this, wxID_ANY, wxPoint(client_size.x, client_size.y), FromDIP(wxSize(430, 200)), wxAUI_NB_TOP | wxAUI_NB_TAB_SPLIT | wxAUI_NB_TAB_MOVE | wxAUI_NB_SCROLL_BUTTONS | wxAUI_NB_MIDDLE_CLICK_CLOSE | wxAUI_NB_TAB_EXTERNAL_MOVE | wxNO_BORDER);
	ctrl->Freeze();
	for(const PendingPage& page : m_pendingPages)
	{
		const auto* artId = std::get_if<wxArtID>(&page.icon);
		const wxBitmapBundle icon = artId
			? wxArtProvider::GetBitmapBundle(*artId, wxART_OTHER, wxSize(16, 16))
			: std::get<wxBitmapBundle>(page.icon);
		ctrl->AddPage(page.panel, page.title, false, icon);
	}
	m_pendingPages.clear();
	ctrl->Thaw();

	SelectDefaultPage();
	Show(!m_Settings.minimize_on_startup);

	m_10msTimer.SetOwner(this, ID_10msTimer);
	Bind(wxEVT_TIMER, &MyFrame::On10msTimer, this, ID_10msTimer);
	m_10msTimer.Start(100);
	m_100msTimer.SetOwner(this, ID_100msTimer);
	Bind(wxEVT_TIMER, &MyFrame::On100msTimer, this, ID_100msTimer);
	m_100msTimer.Start(100);

	//wxWindow::RegisterHotKey(HOTKEY_ID_NUM_LOCK, wxMOD_NONE, VK_NUMLOCK);
	//SetClientSize(800, 600);

	is_initialized = true;
}

void MyFrame::PostNotification(AppNotification notification)
{
	std::scoped_lock lock(m_notificationMutex);
	m_pendingNotifications.push_back(std::move(notification));
}

void MyFrame::HandleNotifications()
{
	std::optional<AppNotification> notification;
	{
		std::scoped_lock lock(m_notificationMutex);
		if(m_pendingNotifications.empty())
			return;
		notification = std::move(m_pendingNotifications.front());
		m_pendingNotifications.pop_front();
	}

	m_NotificationPresenter.Present(*notification);
}
