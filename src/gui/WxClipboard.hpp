#pragma once

#include "interface/IClipboard.hpp"

// !\brief The wxWidgets clipboard adapter.
//
// Lives in the GUI target because wxTheClipboard does; everything that only
// wants "read text, write text" depends on IClipboard instead.
class WxClipboard : public IClipboard
{
public:
    [[nodiscard]] std::optional<std::string> GetText() override;
    bool SetText(const std::string& text) override;
};
