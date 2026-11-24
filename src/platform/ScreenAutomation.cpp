#include "pch_core.hpp"

#include "platform/ScreenAutomation.hpp"

#ifdef WINDOWSHELPER_X11_MACROS
#include "CustomMacro.hpp"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include <X11/Xutil.h>
#include <lodepng.h>
extern "C" {
#include <xdo.h>
}
#else
#include "ImageRecognition.hpp"
#endif

namespace platform
{
#ifdef WINDOWSHELPER_X11_MACROS
namespace
{
// Initialize Xlib before wxWidgets or a macro worker opens a display.
const bool x11_threads_available = XInitThreads() != 0;
std::mutex input_mutex;

using Xdo = std::unique_ptr<xdo_t, decltype(&xdo_free)>;

Xdo OpenDisplay()
{
    const char* display = std::getenv("DISPLAY");
    Xdo client(x11_threads_available && display && *display ? xdo_new(display) : nullptr, xdo_free);
    if(client)
        client->quiet = 1;
    return client;
}

Window ForegroundWindow(const xdo_t* client)
{
    Window window = None;
    if(xdo_get_active_window(client, &window) != 0 || window == None)
    {
        if(xdo_get_focused_window_sane(client, &window) != 0 || window == None)
            xdo_get_focused_window(client, &window);
    }
    return window == PointerRoot ? None : window;
}

std::string WindowTitle(const xdo_t* client, Window window)
{
    unsigned char* buffer = nullptr;
    int length = 0;
    int type = 0;
    if(window == None || xdo_get_window_name(client, window, &buffer, &length, &type) != 0 || !buffer)
        return {};
    const std::unique_ptr<unsigned char, decltype(&XFree)> owned(buffer, XFree);
    return length > 0 ? std::string(reinterpret_cast<const char*>(buffer), static_cast<std::size_t>(length)) : std::string{};
}

bool IsWindowForProcess(const xdo_t* client, Window window, const std::string& process)
{
    const int pid = xdo_get_pid_window(client, window);
    if(pid > 0)
    {
        std::error_code error;
        const auto path = std::filesystem::read_symlink("/proc/" + std::to_string(pid) + "/exe", error);
        if(!error && path.filename() == process)
            return true;
    }

    XClassHint hint{};
    if(!XGetClassHint(client->xdpy, window, &hint))
        return false;
    const std::unique_ptr<char, decltype(&XFree)> name(hint.res_name, XFree);
    const std::unique_ptr<char, decltype(&XFree)> class_name(hint.res_class, XFree);
    return (name && process == name.get()) || (class_name && process == class_name.get());
}

std::string KeySymbol(std::uint16_t scan_code)
{
    std::string key = CustomMacro::GetKeyStringFromScanCode(scan_code);
    if(key.size() == 1)
    {
        if(key[0] >= 'A' && key[0] <= 'Z')
            key[0] += 'a' - 'A';
        return key;
    }
    if(key.starts_with('F') && key.size() <= 3)
        return key;
    if(key.starts_with("NUM_") && key.size() == 5)
        return "KP_" + key.substr(4);

    static constexpr std::pair<std::string_view, std::string_view> symbols[] = {
        {"LCTRL", "Control_L"}, {"RCTRL", "Control_R"}, {"LALT", "Alt_L"}, {"RALT", "Alt_R"},
        {"LSHIFT", "Shift_L"}, {"RSHIFT", "Shift_R"}, {"LGUI", "Super_L"}, {"RGUI", "Super_R"},
        {"BACKSPACE", "BackSpace"}, {"TAB", "Tab"}, {"ENTER", "Return"}, {"ESC", "Escape"}, {"SPACE", "space"},
        {"PAGEUP", "Page_Up"}, {"PAGEDOWN", "Page_Down"}, {"END", "End"}, {"HOME", "Home"},
        {"PRINT", "Print"}, {"INSERT", "Insert"}, {"DELETE", "Delete"},
        {"NUM_MUL", "KP_Multiply"}, {"NUM_DOT", "KP_Decimal"}, {"NUM_PLUS", "KP_Add"},
        {"NUM_MINUS", "KP_Subtract"}, {"NUM_DIV", "KP_Divide"},
        {"LEFT", "Left"}, {"RIGHT", "Right"}, {"UP", "Up"}, {"DOWN", "Down"},
    };
    for(const auto& [name, symbol] : symbols)
        if(name == key)
            return std::string(symbol);
    return {};
}

struct TemplatePixel
{
    int x;
    int y;
    unsigned long rgb;
};

unsigned long ColorChannel(unsigned long pixel, unsigned long mask)
{
    if(mask == 0)
        return 0;
    const auto shift = std::countr_zero(mask);
    return ((pixel & mask) >> shift) * 255 / (mask >> shift);
}

bool FindImageInWindow(Display* display, Window window, int width, int height,
    const std::vector<TemplatePixel>& pixels, int& x, int& y)
{
    XWindowAttributes attributes{};
    int root_x = 0, root_y = 0;
    Window child = None;
    if(window == None || !XGetWindowAttributes(display, window, &attributes) || attributes.map_state != IsViewable ||
        !XTranslateCoordinates(display, window, attributes.root, 0, 0, &root_x, &root_y, &child))
        return false;

    const int left = std::clamp(-root_x, 0, attributes.width);
    const int top = std::clamp(-root_y, 0, attributes.height);
    const int right = std::clamp(WidthOfScreen(attributes.screen) - root_x, 0, attributes.width);
    const int bottom = std::clamp(HeightOfScreen(attributes.screen) - root_y, 0, attributes.height);
    if(right - left < width || bottom - top < height)
        return false;

    const auto destroy_image = [](XImage* image) { XDestroyImage(image); };
    const std::unique_ptr<XImage, decltype(destroy_image)> image(XGetImage(display, window, left, top,
        static_cast<unsigned>(right - left), static_cast<unsigned>(bottom - top), AllPlanes, ZPixmap), destroy_image);
    if(!image)
        return false;

    for(int row = 0; row <= image->height - height; ++row)
    {
        for(int col = 0; col <= image->width - width; ++col)
        {
            const auto matches = [&](const TemplatePixel& sample)
            {
                const auto value = XGetPixel(image.get(), col + sample.x, row + sample.y);
                const auto rgb = (ColorChannel(value, image->red_mask) << 16) |
                    (ColorChannel(value, image->green_mask) << 8) | ColorChannel(value, image->blue_mask);
                return rgb == sample.rgb;
            };
            if(std::ranges::all_of(pixels, matches))
            {
                x = root_x + left + col;
                y = root_y + top + row;
                return true;
            }
        }
    }
    return false;
}
}

std::string ScreenAutomation::ForegroundWindowTitle()
{
    const std::lock_guard lock(input_mutex);
    const auto client = OpenDisplay();
    return client ? WindowTitle(client.get(), ForegroundWindow(client.get())) : std::string{};
}

bool ScreenAutomation::TypeText(const std::string& text)
{
    const std::lock_guard lock(input_mutex);
    const auto client = OpenDisplay();
    return client && xdo_enter_text_window(client.get(), CURRENTWINDOW, text.c_str(), 12000) == 0;
}

bool ScreenAutomation::SendKeyCombination(std::span<const std::uint16_t> keys)
{
    std::string sequence;
    for(const auto scan_code : keys)
    {
        const auto symbol = KeySymbol(scan_code);
        if(symbol.empty())
            return false;
        if(!sequence.empty())
            sequence += '+';
        sequence += symbol;
    }

    const std::lock_guard lock(input_mutex);
    const auto client = OpenDisplay();
    return !sequence.empty() && client && xdo_send_keysequence_window(client.get(), CURRENTWINDOW, sequence.c_str(), 12000) == 0;
}

bool ScreenAutomation::MovePointer(long x, long y, bool interpolate)
{
    if(!std::in_range<int>(x) || !std::in_range<int>(y))
        return false;

    const std::lock_guard lock(input_mutex);
    const auto client = OpenDisplay();
    if(!client)
        return false;
    const auto window = ForegroundWindow(client.get());
    int origin_x = 0, origin_y = 0;
    int screen = DefaultScreen(client->xdpy);
    if(window != None)
    {
        XWindowAttributes attributes{};
        Window child = None;
        if(!XGetWindowAttributes(client->xdpy, window, &attributes) ||
           !XTranslateCoordinates(client->xdpy, window, attributes.root, 0, 0, &origin_x, &origin_y, &child))
            return false;
        screen = XScreenNumberOfScreen(attributes.screen);
    }
    const auto target_x = static_cast<long long>(origin_x) + x;
    const auto target_y = static_cast<long long>(origin_y) + y;
    if(!std::in_range<int>(target_x) || !std::in_range<int>(target_y))
        return false;

    if(interpolate)
    {
        int from_x = 0, from_y = 0, from_screen = 0;
        if(xdo_get_mouse_location(client.get(), &from_x, &from_y, &from_screen) == 0 && from_screen == screen)
        {
            constexpr int steps = 24;
            for(int step = 1; step < steps; ++step)
            {
                const double progress = static_cast<double>(step) / steps;
                const int next_x = static_cast<int>(std::lround(std::lerp(static_cast<double>(from_x), static_cast<double>(target_x), progress)));
                const int next_y = static_cast<int>(std::lround(std::lerp(static_cast<double>(from_y), static_cast<double>(target_y), progress)));
                if(xdo_move_mouse(client.get(), next_x, next_y, screen) != 0)
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
        }
    }
    return xdo_move_mouse(client.get(), static_cast<int>(target_x), static_cast<int>(target_y), screen) == 0;
}

bool ScreenAutomation::SendMouseButton(MacroMouseButton button, MacroMouseAction action)
{
    int code = 0;
    switch(button)
    {
    case MacroMouseButton::Left: code = Button1; break;
    case MacroMouseButton::Middle: code = Button2; break;
    case MacroMouseButton::Right: code = Button3; break;
    default: return false;
    }

    const std::lock_guard lock(input_mutex);
    const auto client = OpenDisplay();
    if(!client)
        return false;
    switch(action)
    {
    case MacroMouseAction::Press: return xdo_mouse_down(client.get(), CURRENTWINDOW, code) == 0;
    case MacroMouseAction::Release: return xdo_mouse_up(client.get(), CURRENTWINDOW, code) == 0;
    case MacroMouseAction::Click: return xdo_click_window(client.get(), CURRENTWINDOW, code) == 0;
    }
    return false;
}

bool ScreenAutomation::BringWindowToForeground(const std::string& process_name, const std::string& window_name)
{
    const std::lock_guard lock(input_mutex);
    const auto client = OpenDisplay();
    if(!client)
        return false;

    xdo_search_t query{};
    query.winname = ".*";
    query.searchmask = SEARCH_NAME | SEARCH_ONLYVISIBLE;
    query.require = xdo_search_t::SEARCH_ALL;
    query.max_depth = -1;
    Window* windows = nullptr;
    unsigned count = 0;
    const auto result = xdo_search_windows(client.get(), &query, &windows, &count);
    const std::unique_ptr<Window, decltype(&std::free)> owned(windows, std::free);
    if(result != 0)
        return false;
    for(unsigned i = 0; i < count; ++i)
    {
        const auto window = windows[i];
        if(IsWindowForProcess(client.get(), window, process_name) && WindowTitle(client.get(), window).find(window_name) != std::string::npos)
            return xdo_activate_window(client.get(), window) == 0 || xdo_focus_window(client.get(), window) == 0;
    }
    return false;
}

bool ScreenAutomation::FindImageOnScreen(const std::string& image_name, int& x, int& y)
{
    std::vector<unsigned char> rgba;
    unsigned width = 0, height = 0;
    if(lodepng::decode(rgba, width, height, image_name) != 0 || !std::in_range<int>(width) || !std::in_range<int>(height))
        return false;

    std::vector<TemplatePixel> pixels;
    for(unsigned row = 0; row < height; ++row)
    {
        for(unsigned col = 0; col < width; ++col)
        {
            const auto index = (static_cast<std::size_t>(row) * width + col) * 4;
            if(rgba[index + 3] != 0)
            {
                const auto rgb = (static_cast<unsigned long>(rgba[index]) << 16) |
                    (static_cast<unsigned long>(rgba[index + 1]) << 8) | rgba[index + 2];
                pixels.push_back({static_cast<int>(col), static_cast<int>(row), rgb});
            }
        }
    }
    if(pixels.empty())
        return false;

    const std::lock_guard lock(input_mutex);
    const auto client = OpenDisplay();
    if(!client)
        return false;
    auto* display = client->xdpy;
    const auto match = [&](Window window)
    {
        return FindImageInWindow(display, window, static_cast<int>(width), static_cast<int>(height), pixels, x, y);
    };
    return match(ForegroundWindow(client.get())) || match(DefaultRootWindow(display));
}

void ScreenAutomation::MoveCursorAndClick(int x, int y)
{
    const std::lock_guard lock(input_mutex);
    const auto client = OpenDisplay();
    if(client && xdo_move_mouse(client.get(), x, y, DefaultScreen(client->xdpy)) == 0)
        xdo_click_window(client.get(), CURRENTWINDOW, Button1);
}
#else
bool ScreenAutomation::BringWindowToForeground(const std::string& process_name, const std::string& window_name)
{
    return ImageRecognition::BringWindowToForegroundByName(process_name, window_name);
}

bool ScreenAutomation::FindImageOnScreen(const std::string& image_name, int& x, int& y)
{
    return ImageRecognition::FindImageOnScreen(image_name, x, y);
}

void ScreenAutomation::MoveCursorAndClick(int x, int y)
{
    ImageRecognition::MoveCursorAndClick(x, y);
}

std::string ScreenAutomation::ForegroundWindowTitle() { return {}; }
bool ScreenAutomation::TypeText(const std::string&) { return false; }
bool ScreenAutomation::SendKeyCombination(std::span<const std::uint16_t>) { return false; }
bool ScreenAutomation::MovePointer(long, long, bool) { return false; }
bool ScreenAutomation::SendMouseButton(MacroMouseButton, MacroMouseAction) { return false; }
#endif
}
