#include "TestFramework.hpp"

#include "utils/EnumNameTable.hpp"

#include <array>
#include <string_view>

namespace
{
enum class Colour
{
    Unknown,
    Red,
    Green,
};

// The shape every converted table has: the fallback is a row of its own, so a
// name and its enumerator cannot come apart the way a map plus a switch could.
inline constexpr utils::EnumNameTable kColours{
    Colour::Unknown,
    std::array<utils::EnumName<Colour>, 3>{{
        { Colour::Unknown, "unknown" },
        { Colour::Red, "red" },
        { Colour::Green, "green" },
    }}
};

// A value with no row, to stand for one added to an enum and not to its table.
enum class Sparse
{
    Known,
    Missing,
};

inline constexpr utils::EnumNameTable kSparse{
    Sparse::Known,
    std::array<utils::EnumName<Sparse>, 1>{{
        { Sparse::Known, "known" },
    }}
};
}

TEST_CASE(EnumNameTableReadsANameBackToItsValue)
{
    EXPECT_TRUE(kColours.FromName("red") == Colour::Red);
    EXPECT_TRUE(kColours.FromName("green") == Colour::Green);
}

TEST_CASE(EnumNameTableWritesAValueBackToItsName)
{
    EXPECT_EQ(kColours.NameOf(Colour::Red), std::string_view("red"));
    EXPECT_EQ(kColours.NameOf(Colour::Green), std::string_view("green"));
}

TEST_CASE(EnumNameTableRoundTripsEveryRow)
{
    /* What the map-plus-switch pairs could not promise: the byte order and the
       comparison operators each had a value that appeared in only one half. */
    for(const auto& entry : kColours.Entries())
    {
        EXPECT_TRUE(kColours.FromName(entry.name) == entry.value);
        EXPECT_EQ(kColours.NameOf(entry.value), entry.name);
    }
}

TEST_CASE(EnumNameTableReadsAnUnknownNameAsTheFallback)
{
    EXPECT_TRUE(kColours.FromName("mauve") == Colour::Unknown);
    EXPECT_TRUE(kColours.FromName("") == Colour::Unknown);
}

TEST_CASE(EnumNameTableWritesAValueWithNoRowAsTheFallbacksName)
{
    /* The default arm the switches these replace all carried. */
    EXPECT_EQ(kSparse.NameOf(Sparse::Missing), std::string_view("known"));
}

TEST_CASE(EnumNameTableIsUsableAtCompileTime)
{
    static_assert(kColours.FromName("green") == Colour::Green);
    static_assert(kColours.NameOf(Colour::Red) == std::string_view("red"));
    EXPECT_TRUE(true);
}
