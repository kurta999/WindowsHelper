#include "TestFramework.hpp"

#include "CryptoPriceParser.hpp"

#include <string>

namespace
{
[[nodiscard]] std::string Object(const char* base, const char* currency, const char* amount)
{
    return std::string(R"({"data":{"base":")") + base + R"(","currency":")" + currency +
        R"(","amount":")" + amount + R"("}})";
}

// !\brief What curl prints for the four endpoints the application asks for.
[[nodiscard]] std::string FourPrices(const char* eth_buy, const char* eth_sell,
    const char* btc_buy, const char* btc_sell)
{
    return Object("ETH", "USD", eth_buy) + Object("ETH", "USD", eth_sell) +
        Object("BTC", "USD", btc_buy) + Object("BTC", "USD", btc_sell);
}
}

TEST_CASE(CryptoPriceParsesTheFourAmountsInRequestOrder)
{
    const auto parsed = crypto_price::ParseCoinbaseResponse(
        FourPrices("3421.06", "3405.11", "97250.5", "96800.25"));

    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->eth_buy.has_value());
    ASSERT_TRUE(parsed->eth_sell.has_value());
    ASSERT_TRUE(parsed->btc_buy.has_value());
    ASSERT_TRUE(parsed->btc_sell.has_value());

    EXPECT_TRUE(*parsed->eth_buy > 3421.0F && *parsed->eth_buy < 3421.1F);
    EXPECT_TRUE(*parsed->eth_sell > 3405.1F && *parsed->eth_sell < 3405.2F);
    EXPECT_TRUE(*parsed->btc_buy > 97250.4F && *parsed->btc_buy < 97250.6F);
    EXPECT_TRUE(*parsed->btc_sell > 96800.2F && *parsed->btc_sell < 96800.3F);
}

TEST_CASE(CryptoPriceHandlesWholeNumbersAndLeadingSeparatorText)
{
    // curl writes progress or a newline before the payload often enough that
    // the text in front of the first object has to be tolerated.
    const auto parsed = crypto_price::ParseCoinbaseResponse(
        "\n" + FourPrices("1", "2", "3", "4"));

    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed->eth_buy, 1.0F);
    EXPECT_EQ(*parsed->eth_sell, 2.0F);
    EXPECT_EQ(*parsed->btc_buy, 3.0F);
    EXPECT_EQ(*parsed->btc_sell, 4.0F);
}

TEST_CASE(CryptoPriceSplitsOnTheObjectMarkerAndKeepsTheLeadingText)
{
    // The pieces point into `response`, so it has to outlive them.
    const std::string response = "noise" + FourPrices("1", "2", "3", "4");
    const auto pieces = crypto_price::SplitResponses(response);

    ASSERT_EQ(pieces.size(), static_cast<std::size_t>(5));
    EXPECT_TRUE(pieces[0] == "noise");
    EXPECT_TRUE(pieces[1].find("\"amount\":\"1\"") != std::string_view::npos);
    EXPECT_TRUE(pieces[4].find("\"amount\":\"4\"") != std::string_view::npos);
}

TEST_CASE(CryptoPriceSplitOfTextWithoutAnyMarkerIsTheTextItself)
{
    const auto pieces = crypto_price::SplitResponses("nothing here");
    ASSERT_EQ(pieces.size(), static_cast<std::size_t>(1));
    EXPECT_TRUE(pieces[0] == "nothing here");

    const auto empty = crypto_price::SplitResponses("");
    ASSERT_EQ(empty.size(), static_cast<std::size_t>(1));
    EXPECT_TRUE(empty[0].empty());
}

TEST_CASE(CryptoPriceRejectsAResponseWithTheWrongNumberOfObjects)
{
    // Three endpoints answered instead of four means one request failed, and
    // the prices would be assigned to the wrong currencies.
    EXPECT_FALSE(crypto_price::ParseCoinbaseResponse(
        Object("ETH", "USD", "1") + Object("ETH", "USD", "2") + Object("BTC", "USD", "3"))
        .has_value());

    EXPECT_FALSE(crypto_price::ParseCoinbaseResponse(
        FourPrices("1", "2", "3", "4") + Object("BTC", "USD", "5")).has_value());

    EXPECT_FALSE(crypto_price::ParseCoinbaseResponse("").has_value());
    EXPECT_FALSE(crypto_price::ParseCoinbaseResponse("<html>502 Bad Gateway</html>").has_value());
}

TEST_CASE(CryptoPriceRejectsTheShellComplainingThatCurlIsMissing)
{
    constexpr const char* windows_message =
        "'curl' is not recognized as an internal or external command,\r\noperable program or batch file.\r\n";

    EXPECT_TRUE(crypto_price::LooksLikeMissingCurl(windows_message));
    EXPECT_FALSE(crypto_price::ParseCoinbaseResponse(windows_message).has_value());

    // Even a response that otherwise looks complete is refused when the shell
    // printed that message in front of it.
    EXPECT_FALSE(crypto_price::ParseCoinbaseResponse(
        std::string(windows_message) + FourPrices("1", "2", "3", "4")).has_value());

    EXPECT_FALSE(crypto_price::LooksLikeMissingCurl(FourPrices("1", "2", "3", "4")));
}

TEST_CASE(CryptoPriceLeavesAnAmountEmptyWhenTheObjectDoesNotCarryOne)
{
    // The old code kept the previous price in this case rather than zeroing it,
    // which is why a missing amount is reported as absent, not as zero.
    const auto parsed = crypto_price::ParseCoinbaseResponse(
        Object("ETH", "USD", "10") +
        R"({"data":{"base":"ETH","currency":"USD"}})" +
        Object("BTC", "USD", "30") + Object("BTC", "USD", "40"));

    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->eth_buy.has_value());
    EXPECT_FALSE(parsed->eth_sell.has_value());
    EXPECT_TRUE(parsed->btc_buy.has_value());
}

TEST_CASE(CryptoPriceAmountExtractionStopsAtTheClosingQuote)
{
    const auto amount = crypto_price::ExtractAmount(R"("amount":"1234.56","extra":"9999")");
    ASSERT_TRUE(amount.has_value());
    EXPECT_TRUE(*amount > 1234.55F && *amount < 1234.57F);
}

TEST_CASE(CryptoPriceAmountExtractionRefusesNonNumericAndMissingFields)
{
    EXPECT_FALSE(crypto_price::ExtractAmount(R"({"data":{"base":"ETH"}})").has_value());
    EXPECT_FALSE(crypto_price::ExtractAmount(R"("amount":"")").has_value());
    EXPECT_FALSE(crypto_price::ExtractAmount(R"("amount":"n/a")").has_value());
    EXPECT_FALSE(crypto_price::ExtractAmount("").has_value());
}

TEST_CASE(CryptoPriceAmountExtractionReadsTheFirstAmountItFinds)
{
    const auto amount = crypto_price::ExtractAmount(R"("amount":"7","amount":"8")");
    ASSERT_TRUE(amount.has_value());
    EXPECT_EQ(*amount, 7.0F);
}
