#pragma once

#include "interface/IScreenAutomation.hpp"

namespace platform
{
// !\brief Native desktop automation used by the macro engine.
class ScreenAutomation final : public IScreenAutomation
{
public:
    bool BringWindowToForeground(const std::string& process_name, const std::string& window_name) override;
    bool FindImageOnScreen(const std::string& image_name, int& x, int& y) override;
    void MoveCursorAndClick(int x, int y) override;
    std::string ForegroundWindowTitle() override;
    bool TypeText(const std::string& text) override;
    bool SendKeyCombination(std::span<const std::uint16_t> keys) override;
    bool MovePointer(long x, long y, bool interpolate) override;
    bool SendMouseButton(MacroMouseButton button, MacroMouseAction action) override;
};
}
