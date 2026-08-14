#include <gtest/gtest.h>

#ifdef PGL_LINUX_TEST_PROGRESS
#include <chrono>
#include <cstdio>

class LinuxTestProgressListener final : public testing::EmptyTestEventListener
{
public:
    void OnTestProgramStart(const testing::UnitTest& unit_test) override
    {
        std::fprintf(stderr, "[LINUX TEST] Program start: %d test(s) selected\n", unit_test.test_to_run_count());
        std::fflush(stderr);
    }

    void OnTestStart(const testing::TestInfo& test_info) override
    {
        start_time = std::chrono::steady_clock::now();
        std::fprintf(stderr, "[LINUX TEST] START %s.%s\n", test_info.test_suite_name(), test_info.name());
        std::fflush(stderr);
    }

    void OnTestEnd(const testing::TestInfo& test_info) override
    {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start_time).count();
        std::fprintf(stderr, "[LINUX TEST] %s %s.%s (%lld ms)\n", test_info.result()->Passed() ? "PASS" : "FAIL",
            test_info.test_suite_name(), test_info.name(), static_cast<long long>(elapsed));
        std::fflush(stderr);
    }

    void OnTestProgramEnd(const testing::UnitTest& unit_test) override
    {
        std::fprintf(stderr, "[LINUX TEST] Program end: %s\n", unit_test.Passed() ? "PASS" : "FAIL");
        std::fflush(stderr);
    }

private:
    std::chrono::steady_clock::time_point start_time{};
};
#endif

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
#ifdef PGL_LINUX_TEST_PROGRESS
    testing::UnitTest::GetInstance()->listeners().Append(new LinuxTestProgressListener());
#endif
    return RUN_ALL_TESTS();
}


