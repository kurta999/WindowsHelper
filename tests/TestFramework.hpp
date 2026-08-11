#pragma once

#include <gtest/gtest.h>

// Keep the repository's concise spelling while using GoogleTest's discovery,
// filtering, parameterization and XML/JUnit output underneath.
#define TEST_CASE(name) TEST(WindowsHelper, name)
