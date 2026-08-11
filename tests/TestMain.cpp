#include "TestFramework.hpp"

#include <iostream>

int main()
{
    int failures = 0;
    for(const auto& test_case : test::Cases())
    {
        try
        {
            test_case.function();
            std::cout << "[PASS] " << test_case.name << '\n';
        }
        catch(const std::exception& error)
        {
            ++failures;
            std::cerr << "[FAIL] " << test_case.name << ": " << error.what() << '\n';
        }
        catch(...)
        {
            ++failures;
            std::cerr << "[FAIL] " << test_case.name << ": unknown exception\n";
        }
    }

    std::cout << (test::Cases().size() - static_cast<size_t>(failures)) << '/'
              << test::Cases().size() << " tests passed\n";
    return failures == 0 ? 0 : 1;
}
