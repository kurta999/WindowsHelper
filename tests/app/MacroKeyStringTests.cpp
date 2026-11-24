#include "pch.hpp"

#include "CustomMacro.hpp"
#include "MacroKeyFrame.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

/* The key string a keypad frame turns into. It used to be built by two
   four-arm else-if chains, which meant a second modifier on the same side was
   dropped and one from each side was appended with no separator between them. */

namespace
{
// !\brief A frame with a correct trailing CRC. Modifier byte order is the one
// macro_key_frame::Parse reads: lctrl, lshift, lalt, lgui, rctrl, rshift,
// ralt, rgui.
[[nodiscard]] std::string FrameWith(std::vector<std::uint8_t> modifiers,
    std::vector<std::uint8_t> keys)
{
    std::string frame;
    frame.push_back('\x01');  /* state: not the all-released frame */
    modifiers.resize(8);
    keys.resize(macro_key_frame::key_count);
    for(const auto byte : modifiers)
        frame.push_back(static_cast<char>(byte));
    for(const auto byte : keys)
        frame.push_back(static_cast<char>(byte));

    const auto crc = macro_key_frame::Crc16Modbus(frame);
    frame.push_back(static_cast<char>(crc & 0xFF));
    frame.push_back(static_cast<char>((crc >> 8) & 0xFF));
    return frame;
}

constexpr std::size_t LCTRL = 0, LSHIFT = 1, LALT = 2, RCTRL = 4, RSHIFT = 5;

[[nodiscard]] std::vector<std::uint8_t> Held(std::initializer_list<std::size_t> which)
{
    std::vector<std::uint8_t> modifiers(8, 0);
    for(const auto index : which)
        modifiers[index] = 1;
    return modifiers;
}

// !\brief Records the key string the engine resolved, by being the macro bound
// to it. Nothing else exposes it.
class Witness final : public IKey
{
public:
    std::string* fired = nullptr;
    std::string name;

    [[nodiscard]] std::unique_ptr<IKey> Clone() const override
    {
        return std::make_unique<Witness>(*this);
    }
    void Execute(const MacroContext&) override { *fired = name; }
    [[nodiscard]] std::string GenerateText(TextFormat) const override { return "WITNESS[]"; }
    [[nodiscard]] const char* GetName() const override { return "Witness"; }
};

// !\brief A macro engine with one witness per candidate key string, so the test
// learns which string was built rather than asserting on one guess.
class Engine
{
public:
    explicit Engine(std::initializer_list<std::string> candidates)
    {
        auto profile = std::make_unique<MacroAppProfile>();
        for(const std::string& candidate : candidates)
        {
            auto witness = std::make_unique<Witness>();
            witness->fired = &fired;
            witness->name = candidate;
            profile->key_vec[candidate].push_back(std::move(witness));
            profile->flags[candidate] = MacroFlags::None;
            profile->bind_name[candidate] = candidate;
        }
        macro.AddMacroProfile(std::move(profile));
    }

    CustomMacro macro;
    std::string fired;
};
}

TEST(MacroKeyStringTest, TwoModifiersOnTheSameSideBothAppear)
{
    /* The left chain was else-if, so holding LSHIFT and LCTRL together produced
       "LSHIFT" and a binding naming both could never fire.

       There is an addon key too because with advanced key binding on - the
       default - a frame carrying only modifiers is deliberately ignored. */
    Engine engine{ "LSHIFT+F1", "LSHIFT+LCTRL+F1", "LCTRL+F1" };

    engine.macro.OnKeypadData(FrameWith(Held({ LSHIFT, LCTRL }), { 0x3A }));

    EXPECT_EQ(engine.fired, "LSHIFT+LCTRL+F1");
}

TEST(MacroKeyStringTest, ModifiersFromBothSidesAreSeparated)
{
    /* The two chains appended into the same string with no separator between
       them, so this produced "LSHIFTRSHIFT". */
    Engine engine{ "LSHIFT+RSHIFT+F1", "LSHIFTRSHIFT+F1", "LSHIFT+F1" };

    engine.macro.OnKeypadData(FrameWith(Held({ LSHIFT, RSHIFT }), { 0x3A }));

    EXPECT_EQ(engine.fired, "LSHIFT+RSHIFT+F1");
}

TEST(MacroKeyStringTest, TheAppendOrderIsShiftAltGuiCtrlLeftBeforeRight)
{
    /* Key strings are order sensitive, and this is the order the else-if
       chains appended in. */
    Engine engine{ "LSHIFT+LALT+LCTRL+RSHIFT+RCTRL+F1",
        "LALT+LSHIFT+LCTRL+RSHIFT+RCTRL+F1" };

    engine.macro.OnKeypadData(
        FrameWith(Held({ LCTRL, LSHIFT, LALT, RCTRL, RSHIFT }), { 0x3A }));

    EXPECT_EQ(engine.fired, "LSHIFT+LALT+LCTRL+RSHIFT+RCTRL+F1");
}

TEST(MacroKeyStringTest, AnAddonKeyFollowsTheModifiersAfterASeparator)
{
    /* 0x3A is F1 in the HID table. */
    Engine engine{ "LCTRL+F1", "LCTRLF1", "F1" };

    engine.macro.OnKeypadData(FrameWith(Held({ LCTRL }), { 0x3A }));

    EXPECT_EQ(engine.fired, "LCTRL+F1");
}

TEST(MacroKeyStringTest, AnAddonKeyAloneCarriesNoSeparator)
{
    Engine engine{ "F1", "+F1" };

    engine.macro.OnKeypadData(FrameWith(Held({}), { 0x3A }));

    EXPECT_EQ(engine.fired, "F1");
}

TEST(MacroKeyStringTest, TheGlobalMacrosRunWithPerApplicationMatchingSwitchedOff)
{
    /* One of the four ways the global macros used to be reached. The other
       three - no profile matched the foreground window, no foreground window,
       not Windows - are what the tests above go through, since
       use_per_app_macro defaults on and these profiles carry no app name. */
    Engine engine{ "F1" };
    engine.macro.use_per_app_macro = false;

    engine.macro.OnKeypadData(FrameWith(Held({}), { 0x3A }));

    EXPECT_EQ(engine.fired, "F1");
}

TEST(MacroKeyStringTest, AShortcutAcceptsGenericModifiersAndAllNumberKeys)
{
    EXPECT_EQ(CustomMacro::GetKeyScanCode("CTRL"), CustomMacro::GetKeyScanCode("LCTRL"));
    EXPECT_EQ(CustomMacro::GetKeyScanCode("SHIFT"), CustomMacro::GetKeyScanCode("LSHIFT"));
    for(const char digit : std::string_view("0123456789"))
        EXPECT_NE(CustomMacro::GetKeyScanCode(std::string(1, digit)), 0xffff);
    KeyCombination valid("CTRL+SHIFT+3");
    EXPECT_EQ(valid.GenerateText(TextFormat::Ini), " KEY_SEQ[LCTRL+LSHIFT+3]");
}

TEST(MacroKeyStringTest, MouseActionsPreserveTheirButtonWhenSaved)
{
    EXPECT_EQ(MousePress("M").GenerateText(TextFormat::Ini), " MOUSE_PRESS[MIDDLE]");
    EXPECT_EQ(MouseRelease("R").GenerateText(TextFormat::Ini), " MOUSE_RELEASE[RIGHT]");
    EXPECT_EQ(MouseClick("L").GenerateText(TextFormat::Ini), " MOUSE_CLICK[LEFT]");
    EXPECT_THROW(MouseClick("invalid"), std::invalid_argument);
}
