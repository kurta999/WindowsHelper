// Tests for the working-day calendar.
//
// Easter drives four of the holidays the counters depend on, and a computus is
// the kind of thing that can be quietly wrong for years because nobody checks
// it against a year they remember. The counting used to read the wall clock
// halfway through, so it could not be checked at all.

#include "TestFramework.hpp"

#include "WorkingDaysCalendar.hpp"

#include <string>

namespace
{
[[nodiscard]] std::string Simple(const working_days::Date& date)
{
    return boost::gregorian::to_simple_string(date);
}

[[nodiscard]] working_days::Date Day(int year, int month, int day)
{
    return working_days::Date(static_cast<unsigned short>(year),
        static_cast<unsigned short>(month), static_cast<unsigned short>(day));
}
}

TEST_CASE(WorkingDaysEasterMatchesThePublishedDates)
{
    // Western (Gregorian) Easter Sunday, as published.
    EXPECT_EQ(Simple(working_days::Easter(2020)), std::string("2020-Apr-12"));
    EXPECT_EQ(Simple(working_days::Easter(2021)), std::string("2021-Apr-04"));
    EXPECT_EQ(Simple(working_days::Easter(2022)), std::string("2022-Apr-17"));
    EXPECT_EQ(Simple(working_days::Easter(2023)), std::string("2023-Apr-09"));
    EXPECT_EQ(Simple(working_days::Easter(2024)), std::string("2024-Mar-31"));
    EXPECT_EQ(Simple(working_days::Easter(2025)), std::string("2025-Apr-20"));
    EXPECT_EQ(Simple(working_days::Easter(2026)), std::string("2026-Apr-05"));
    EXPECT_EQ(Simple(working_days::Easter(2027)), std::string("2027-Mar-28"));
}

TEST_CASE(WorkingDaysEasterHoldsAtTheEdgesOfItsRange)
{
    // The earliest and latest Easter can fall, and a century year, where the
    // Gregorian correction terms earn their keep.
    EXPECT_EQ(Simple(working_days::Easter(1818)), std::string("1818-Mar-22"));
    EXPECT_EQ(Simple(working_days::Easter(1943)), std::string("1943-Apr-25"));
    EXPECT_EQ(Simple(working_days::Easter(2000)), std::string("2000-Apr-23"));
    EXPECT_EQ(Simple(working_days::Easter(2100)), std::string("2100-Mar-28"));
}

TEST_CASE(WorkingDaysEasterAlwaysLandsOnASunday)
{
    for(int year = 1900; year <= 2200; ++year)
    {
        const auto easter = working_days::Easter(year);
        EXPECT_TRUE(easter.day_of_week() == boost::gregorian::Sunday);
        EXPECT_TRUE(easter >= Day(year, 3, 22) && easter <= Day(year, 4, 25));
    }
}

TEST_CASE(WorkingDaysWeekendsAreSaturdayAndSunday)
{
    EXPECT_TRUE(working_days::IsWeekend(Day(2026, 8, 15)));  /* Saturday */
    EXPECT_TRUE(working_days::IsWeekend(Day(2026, 8, 16)));  /* Sunday */
    EXPECT_FALSE(working_days::IsWeekend(Day(2026, 8, 17))); /* Monday */
    EXPECT_FALSE(working_days::IsWeekend(Day(2026, 8, 21))); /* Friday */
}

TEST_CASE(WorkingDaysEachCountryKeepsItsOwnHolidays)
{
    const auto slovak = working_days::SlovakHolidays(2026);
    const auto hungarian = working_days::HungarianHolidays(2026);
    const auto austrian = working_days::AustrianHolidays(2026);

    // Fixed days that only one of the three observes.
    EXPECT_TRUE(slovak.contains(Day(2026, 7, 5)));       /* St. Cyril and Methodius */
    EXPECT_FALSE(hungarian.contains(Day(2026, 7, 5)));
    EXPECT_FALSE(austrian.contains(Day(2026, 7, 5)));

    EXPECT_TRUE(hungarian.contains(Day(2026, 3, 15)));   /* Revolution Day */
    EXPECT_FALSE(slovak.contains(Day(2026, 3, 15)));

    EXPECT_TRUE(austrian.contains(Day(2026, 10, 26)));   /* National Day */
    EXPECT_FALSE(slovak.contains(Day(2026, 10, 26)));

    // New Year's Day is common to all three.
    for(const auto& holidays : {slovak, hungarian, austrian})
        EXPECT_TRUE(holidays.contains(Day(2026, 1, 1)));
}

TEST_CASE(WorkingDaysMoveableFeastsFollowEaster)
{
    const auto easter = working_days::Easter(2026);  /* 2026-Apr-05 */
    const auto slovak = working_days::SlovakHolidays(2026);
    const auto hungarian = working_days::HungarianHolidays(2026);
    const auto austrian = working_days::AustrianHolidays(2026);

    // Easter Monday everywhere; Sunday itself is never in the set.
    for(const auto& holidays : {slovak, hungarian, austrian})
    {
        EXPECT_TRUE(holidays.contains(easter + boost::gregorian::days(1)));
        EXPECT_FALSE(holidays.contains(easter));
    }

    // Pentecost Monday in Hungary and Austria but not Slovakia.
    EXPECT_TRUE(hungarian.contains(easter + boost::gregorian::days(50)));
    EXPECT_TRUE(austrian.contains(easter + boost::gregorian::days(50)));
    EXPECT_FALSE(slovak.contains(easter + boost::gregorian::days(50)));

    // Ascension and Corpus Christi are Austrian only.
    EXPECT_TRUE(austrian.contains(easter + boost::gregorian::days(39)));
    EXPECT_TRUE(austrian.contains(easter + boost::gregorian::days(60)));
    EXPECT_FALSE(hungarian.contains(easter + boost::gregorian::days(39)));
}

TEST_CASE(WorkingDaysHolidaySetsAreTheExpectedSize)
{
    // Fixed days plus the moveable ones, minus any that coincide.
    EXPECT_EQ(working_days::SlovakHolidays(2026).size(), std::size_t{14});
    EXPECT_EQ(working_days::HungarianHolidays(2026).size(), std::size_t{8});
    EXPECT_EQ(working_days::AustrianHolidays(2026).size(), std::size_t{13});
}

TEST_CASE(WorkingDaysCountsWeekdaysThatAreNotHolidays)
{
    // August 2026: 31 days, 21 weekdays, and no Slovak holiday except the 29th,
    // which is a Saturday - so it costs a holiday but no working day.
    const auto slovak = working_days::SlovakHolidays(2026);
    const auto count = working_days::CountBetween(Day(2026, 8, 1), Day(2026, 8, 31), slovak, 8);

    EXPECT_TRUE(working_days::IsWeekend(Day(2026, 8, 29)));
    EXPECT_EQ(count.working_days, 21);
    EXPECT_EQ(count.holidays, 1);
}

TEST_CASE(WorkingDaysCountsAHolidayThatFallsOnAWeekdayAgainstTheWorkingDays)
{
    // January 2026 has 22 weekdays. New Year's Day is a Thursday and Epiphany a
    // Tuesday, so both come out of the working days.
    const auto slovak = working_days::SlovakHolidays(2026);
    const auto count = working_days::CountBetween(Day(2026, 1, 1), Day(2026, 1, 31), slovak, 1);

    EXPECT_FALSE(working_days::IsWeekend(Day(2026, 1, 1)));
    EXPECT_FALSE(working_days::IsWeekend(Day(2026, 1, 6)));
    EXPECT_EQ(count.working_days, 20);
    EXPECT_EQ(count.holidays, 2);
}

TEST_CASE(WorkingDaysNamesTheHolidaysItListsForTheChosenMonth)
{
    const auto slovak = working_days::SlovakHolidays(2026);
    const auto count = working_days::CountBetween(Day(2026, 1, 1), Day(2026, 1, 31), slovak, 1);

    EXPECT_EQ(count.holidays_text, std::string("1. New Year's Day\n6. Epiphany\n"));
}

TEST_CASE(WorkingDaysListsOnlyTheMonthItWasAskedAboutButCountsTheWholeRange)
{
    // The counting used to take the month from the wall clock, so the same
    // range gave different text depending on when it ran.
    const auto slovak = working_days::SlovakHolidays(2026);
    const auto range_start = Day(2026, 1, 1);
    const auto range_end = Day(2026, 12, 31);

    const auto january = working_days::CountBetween(range_start, range_end, slovak, 1);
    const auto december = working_days::CountBetween(range_start, range_end, slovak, 12);

    EXPECT_EQ(january.working_days, december.working_days);
    EXPECT_EQ(january.holidays, december.holidays);
    EXPECT_EQ(january.holidays_text, std::string("1. New Year's Day\n6. Epiphany\n"));
    EXPECT_EQ(december.holidays_text,
        std::string("24. Christmas Eve\n25. Christmas Day\n26. St. Stephen's Day\n"));
}

TEST_CASE(WorkingDaysAnEmptyRangeCountsNothing)
{
    const auto slovak = working_days::SlovakHolidays(2026);
    const auto count = working_days::CountBetween(Day(2026, 8, 10), Day(2026, 8, 9), slovak, 8);

    EXPECT_EQ(count.working_days, 0);
    EXPECT_EQ(count.holidays, 0);
    EXPECT_TRUE(count.holidays_text.empty());
}

TEST_CASE(WorkingDaysASingleDayRangeIsCounted)
{
    const auto slovak = working_days::SlovakHolidays(2026);

    const auto weekday = working_days::CountBetween(Day(2026, 8, 17), Day(2026, 8, 17), slovak, 8);
    EXPECT_EQ(weekday.working_days, 1);

    const auto holiday = working_days::CountBetween(Day(2026, 1, 1), Day(2026, 1, 1), slovak, 1);
    EXPECT_EQ(holiday.working_days, 0);
    EXPECT_EQ(holiday.holidays, 1);
}

TEST_CASE(WorkingDaysNamesEveryFixedHolidayAndMarksTheMoveableOnes)
{
    const auto named = working_days::Descriptions(working_days::AustrianHolidays(2026));

    EXPECT_EQ(named.at("2026-Jan-01"), std::string("New Year's Day"));
    EXPECT_EQ(named.at("2026-Oct-26"), std::string("National Day"));
    EXPECT_EQ(named.at("2026-Dec-08"), std::string("Immaculate Conception"));

    // Easter Monday 2026 is 6 April, which no fixed table names.
    EXPECT_EQ(named.at("2026-Apr-06"), std::string("Unknown Holiday"));
}
