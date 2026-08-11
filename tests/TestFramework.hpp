#pragma once

#include <exception>
#include <functional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace test
{
struct Case
{
    std::string name;
    std::function<void()> function;
};

inline std::vector<Case>& Cases()
{
    static std::vector<Case> cases;
    return cases;
}

class Registrar
{
public:
    Registrar(std::string name, std::function<void()> function)
    {
        Cases().push_back({std::move(name), std::move(function)});
    }
};

[[noreturn]] inline void Fail(const char* expression, const char* file, int line, const std::string& detail = {})
{
    std::ostringstream message;
    message << file << ':' << line << ": expectation failed: " << expression;
    if(!detail.empty())
        message << " (" << detail << ')';
    throw std::runtime_error(message.str());
}

template<typename Actual, typename Expected>
void ExpectEqual(const Actual& actual, const Expected& expected, const char* expression, const char* file, int line)
{
    if(!(actual == expected))
    {
        std::ostringstream detail;
        detail << "actual=" << actual << ", expected=" << expected;
        Fail(expression, file, line, detail.str());
    }
}
}

#define TEST_CASE(name) \
    static void name(); \
    static const test::Registrar name##_registrar(#name, &name); \
    static void name()

#define EXPECT_TRUE(expression) \
    do { if(!(expression)) test::Fail(#expression, __FILE__, __LINE__); } while(false)

#define EXPECT_FALSE(expression) \
    do { if(expression) test::Fail("!(" #expression ")", __FILE__, __LINE__); } while(false)

#define EXPECT_EQ(actual, expected) \
    test::ExpectEqual((actual), (expected), #actual " == " #expected, __FILE__, __LINE__)
