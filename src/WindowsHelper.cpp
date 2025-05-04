#include "pch.hpp"

//#include <podofo/podofo.h>

//using namespace PoDoFo;

IMPLEMENT_APP(MyApp)
/*
struct TableColumn {
    std::string title;
    double width; // Width in points (1/72 inch)
};

void DrawGrid(PdfPage& page, const std::vector<TableColumn>& columns,
    const std::vector<std::vector<std::string>>& data) {
    PdfPainter painter;
    painter.SetCanvas(page);

    // Create font (use standard 14 font for better compatibility)
    auto& doc = page.GetDocument();
    PdfFont* font = doc.GetFonts().SearchFont("Helvetica");
    if (font == nullptr)
		font = &doc.GetFonts().GetOrCreateFont("Helvetica", PdfFontCreateParams());
    painter.TextState.SetFont(*font, 10.0);

    // Page dimensions
    auto pageSize = page.GetRect();
    const double margin = 5.0;
    const double rowHeight = 20.0;
    const double headerHeight = 25.0;

    // Calculate total table width
    double totalWidth = 0.0;
    for (const auto& col : columns) {
        totalWidth += col.width;
    }

    // Starting position (top-left of table)
    double x = margin;
    double y = pageSize.Height - margin;

    // Draw column headers
    painter.GraphicsState.SetFillColor(PdfColor(0.2, 0.4, 0.6)); // Dark blue background
    painter.DrawRectangle(x, y - headerHeight, totalWidth, headerHeight,
        PdfPathDrawMode::Fill);

    painter.GraphicsState.SetFillColor(PdfColor(1.0, 1.0, 1.0)); // White text
    for (const auto& col : columns) {
        // Center text in column
        auto textWidth = font->GetStringLength(col.title, painter.TextState);
        double textX = x + (col.width - textWidth) / 2.0;

        painter.DrawText(col.title, textX, y - headerHeight + 15);
        x += col.width;
    }

    // Draw header bottom line
    painter.GraphicsState.SetStrokeColor(PdfColor(0.0, 0.0, 0.0));
    painter.GraphicsState.SetLineWidth(1.0);
    painter.DrawLine(margin, y - headerHeight, margin + totalWidth, y - headerHeight);

    // Draw data rows
    y -= headerHeight;
    bool alternate = false;
    for (const auto& row : data) {
        x = margin;
        alternate = !alternate;

        // Row background
        painter.GraphicsState.SetFillColor(
            alternate ? PdfColor(0.95, 0.95, 0.95) : PdfColor(0.9, 0.9, 0.9));
        painter.DrawRectangle(x, y - rowHeight, totalWidth, rowHeight,
            PdfPathDrawMode::Fill);

        // Row content
        painter.GraphicsState.SetFillColor(PdfColor(0.0, 0.0, 0.0));
        for (size_t i = 0; i < row.size() && i < columns.size(); ++i) {
            // Left-align text with 5pt padding
            painter.DrawText(row[i], x + 5, (y - rowHeight) + 5);
            x += columns[i].width;
        }

        // Draw row bottom line
        painter.GraphicsState.SetLineWidth(0.3);
        painter.DrawLine(margin, y - rowHeight, margin + totalWidth, y - rowHeight);

        y -= rowHeight;
    }

    // Draw vertical lines
    x = margin;
    painter.GraphicsState.SetLineWidth(0.5);
    for (size_t i = 0; i <= columns.size(); ++i) {
        painter.DrawLine(x, pageSize.Height - margin, x, y);
        if (i < columns.size()) {
            x += columns[i].width;
        }
    }
}

void CreateCustomGridPdf(const std::string& filename) {
    PdfMemDocument document;

    // Define custom columns with titles and widths
    std::vector<TableColumn> columns = {
        {"ID", 60.0},           // Narrow column for IDs
        {"Employee Name", 150.0}, // Wider for names
        {"Position", 120.0},
        {"Department", 100.0},
        {"Salary", 80.0},
        {"Start Date", 90.0}
    };

    // Sample data
    std::vector<std::vector<std::string>> data = {
        {"E1001", "John A. Smith", "Senior Engineer", "R&D", "$95,000", "2018-05-15"},
        {"E1002", "Sarah L. Johnson", "Marketing Lead", "Marketing", "$82,500", "2019-11-03"},
        {"E1003", "Michael T. Brown", "HR Manager", "Human Resources", "$78,000", "2020-02-20"},
        {"E1004", "Emily R. Davis", "Principal Engineer", "R&D", "$112,000", "2017-07-10"}
    };

    // Create page
    auto& page = document.GetPages().CreatePage(PdfPage::CreateStandardPageSize(PdfPageSize::A3));

    // Draw the grid
    DrawGrid(page, columns, data);

    // Save document
    document.Save(filename);
    std::cout << "PDF with custom grid created: " << filename << std::endl;
}
*/
bool MyApp::OnInit()
{
    if(!wxApp::OnInit())
        return false;
    /*
    CreateCustomGridPdf("custom_grid_podofo_0.10.4.pdf");

    try {
        // Create a new PDF document
        PdfMemDocument document;

        // Create a page
        PdfPage& page = document.GetPages().CreatePage(PdfPage::CreateStandardPageSize(PdfPageSize::A4));

        PdfPainter painter;
		painter.SetCanvas(page);

		PdfFontCreateParams params;
        // The created PdfFont will be deleted by the PdfDocument.
        PdfFont* font = document.GetFonts().SearchFont("Arial");
        painter.TextState.SetFont(*font, 12);

        // Table settings
        const int rows = 5;
        const int cols = 3;
        const double startX = 50.0;
        const double startY = 750.0;
        const double cellWidth = 150.0;
        const double cellHeight = 30.0;

        // Column headers
        const char* headers[] = { "Name", "Age", "Country" };
        const char* data[rows][cols] = {
            {"Alice", "30", "USA"},
            {"Bob", "25", "UK"},
            {"Charlie", "35", "Canada"},
            {"Diana", "28", "Germany"},
            {"Evan", "40", "Australia"}
        };

        // Draw header row
        for (int col = 0; col < cols; ++col) {
            double x = startX + col * cellWidth;
            painter.DrawRectangle(x, startY, cellWidth, cellHeight);
            painter.DrawText(headers[col], x + 8, startY + 10);
        }

        // Draw data rows
        for (int row = 0; row < rows; ++row) {
            for (int col = 0; col < cols; ++col) {
                double x = startX + col * cellWidth;
                double y = startY - (row + 1) * cellHeight;
                painter.DrawRectangle(x, y, cellWidth, cellHeight);
                painter.DrawText(data[row][col], x + 8, y + 10);
            }
        }
        
        painter.FinishDrawing();
        document.Save("Example.pdf");

        std::cout << "PDF with table generated successfully.\n";
    }
    catch (const PdfError& e) 
    {
        DBG(e.what());
        return -1;
    }
    */
    ExceptionHandler::Register();

    can_entry = std::make_unique<CanEntryHandler>(xml, rx_xml, mapping_xml);
    cmd_executor = std::make_unique<CmdExecutor>();
    did_handler = std::make_unique<DidHandler>(did_xml_loader, did_xml_chace_loader, can_entry.get());
    modbus_handler = std::make_unique<ModbusEntryHandler>(modbus_entry_loader);
    alarm_entry = std::make_unique<AlarmEntryHandler>(alarm_entry_loader);
    time_tracker = std::make_unique<TimeTracker>();

    Settings::Get()->Init();
    SerialPort::Get()->Init();
    CanSerialPort::Get()->Init();
    Server::Get()->Init();
    Sensors::Get()->Init();
    PrintScreenSaver::Get()->Init();
    DirectoryBackup::Get()->Init();
    SerialTcpBackend::Get()->Init();
    CorsairHid::Get()->Init();
    BsecHandler::Get()->Init();
    WorkingDays::Get()->Update();

    can_entry->Init();
    cmd_executor->Init();
    did_handler->Init();
    modbus_handler->Init();
    alarm_entry->Init();
    time_tracker->Init();

    if(!wxTaskBarIcon::IsAvailable())
        LOG(LogLevel::Warning, "There appears to be no system tray support in your current environment. This app may not behave as expected.");
    MyFrame* frame = new MyFrame(wxT("WindowsHelper"));
    SetTopWindow(frame);
    is_init_finished = true;
    TerminalHotkey::Get()->UpdateHotkeyRegistration();
    return true;
}

int MyApp::OnExit()
{
    is_init_finished = false;
    
    CanSerialPort::CSingleton::Destroy();

    did_handler.reset(nullptr);  /* First this has to be destructed, because it uses CanEntryHandler */
    can_entry.reset(nullptr);
    cmd_executor.reset(nullptr);
    modbus_handler.reset(nullptr);

    IdlePowerSaver::CSingleton::Destroy();  /* Restore CPU power to 100%, this has to be destructed before Logger */
    Settings::CSingleton::Destroy();
    CustomMacro::CSingleton::Destroy();
    Server::CSingleton::Destroy();
    Sensors::CSingleton::Destroy();
    DatabaseLogic::CSingleton::Destroy();
    PrintScreenSaver::CSingleton::Destroy();
    DirectoryBackup::CSingleton::Destroy();
    DatabaseLogic::CSingleton::Destroy();
    SerialTcpBackend::CSingleton::Destroy();
    SerialPort::CSingleton::Destroy();
    CorsairHid::CSingleton::Destroy();
    Logger::CSingleton::Destroy();
    return true;
}

void MyApp::OnUnhandledException()
{
    try
    {
        throw;
    }
    catch(const std::exception& e)
    {
#ifdef _WIN32
        MessageBoxA(NULL, e.what(), "std::exception caught", MB_OK);
#endif
    }
    catch(...)
    {
#ifdef _WIN32
        MessageBoxA(NULL, "Unknown exception", "exception caught", MB_OK);
#endif
    }
}