#include "TestFramework.hpp"

#include "utils/SourceFileName.hpp"

/* The logger writes this into every line it emits, and it used to compute it
   with a reverse scan whose no-separator case was handled thirty lines away as
   a null check. */

TEST_CASE(BareFileNameTakesWhatFollowsTheLastSeparator)
{
    EXPECT_TRUE(utils::BareFileName(R"(C:\GIT_local\WindowsHelper\src\Logger.cpp)") == "Logger.cpp");
    EXPECT_TRUE(utils::BareFileName("/home/user/project/src/Logger.cpp") == "Logger.cpp");
}

TEST_CASE(BareFileNameHandlesEitherSeparatorAndBothMixed)
{
    /* MSVC hands back backslashes, CMake-generated paths often mix them. */
    EXPECT_TRUE(utils::BareFileName(R"(C:/GIT_local\WindowsHelper/src\Logger.cpp)") == "Logger.cpp");
    EXPECT_TRUE(utils::BareFileName(R"(src/utils\HexBytes.hpp)") == "HexBytes.hpp");
}

TEST_CASE(APathWithNoSeparatorIsAlreadyBare)
{
    /* The old scan left its result null here and a separate line thirty lines
       below turned that back into the whole path. */
    EXPECT_TRUE(utils::BareFileName("Logger.cpp") == "Logger.cpp");
}

TEST_CASE(APathEndingInASeparatorYieldsNothing)
{
    EXPECT_TRUE(utils::BareFileName(R"(C:\GIT_local\src\)").empty());
    EXPECT_TRUE(utils::BareFileName("/").empty());
}

TEST_CASE(AnEmptyPathIsEmpty)
{
    EXPECT_TRUE(utils::BareFileName("").empty());
}

TEST_CASE(BareFileNameIsUsableAtCompileTime)
{
    static_assert(utils::BareFileName(R"(a\b\c.cpp)") == "c.cpp");
    static_assert(utils::BareFileName("c.cpp") == "c.cpp");
    EXPECT_TRUE(true);
}
