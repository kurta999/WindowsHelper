#include "pch.hpp"

#include <gtest/gtest.h>

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);

    // The end-to-end tests exercise error paths on purpose, so the log would
    // otherwise be dominated by expected warnings.
    Logger::Get()->SetDefaultLogLevel(LogLevel::Warning);

    const int result = RUN_ALL_TESTS();
    Logger::Destroy();
    return result;
}
