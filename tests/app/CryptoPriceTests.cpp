// Tests for the crypto price holder.
//
// Fetching is a shell call to curl and is not exercised here. What is, is what
// the class does with the answer once it has one, and the guard that keeps it
// from asking at all when the feature is switched off. The parsing itself is
// covered by CryptoPriceParserTests in the dependency-free suite.

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace
{
[[nodiscard]] std::string Object(const char* amount)
{
    return std::string(R"({"data":{"base":"ETH","currency":"USD","amount":")") + amount + R"("}})";
}

[[nodiscard]] std::string FourPrices(const char* eth_buy, const char* eth_sell,
    const char* btc_buy, const char* btc_sell)
{
    return Object(eth_buy) + Object(eth_sell) + Object(btc_buy) + Object(btc_sell);
}

class CryptoPriceTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        /* A plain instance, now that this is not a singleton: no global to
           reset between cases and no order dependence left between them. */
        prices = std::make_unique<CryptoPrice>();
        m_previousInterval = Settings::Get()->crypto_price_update;
    }

    void TearDown() override
    {
        Settings::Get()->crypto_price_update = m_previousInterval;
        prices.reset();
    }

    std::unique_ptr<CryptoPrice> prices;

private:
    std::uint16_t m_previousInterval = 0;
};
}

TEST_F(CryptoPriceTest, AGoodResponseStoresAllFourPricesAndFlagsThemAsNew)
{
    prices->ApplyResponse(FourPrices("3421.06", "3405.11", "97250.5", "96800.25"));

    EXPECT_FLOAT_EQ(prices->GetEthBuy(), 3421.06f);
    EXPECT_FLOAT_EQ(prices->GetEthSell(), 3405.11f);
    EXPECT_FLOAT_EQ(prices->GetBtcBuy(), 97250.5f);
    EXPECT_FLOAT_EQ(prices->GetBtcSell(), 96800.25f);

    EXPECT_TRUE(prices->ConsumePending()) << "new data has to be announced once";
    EXPECT_FALSE(prices->ConsumePending()) << "and only once";
}

TEST_F(CryptoPriceTest, ARefusedResponseLeavesThePreviousPricesAndRaisesNothing)
{
    prices->ApplyResponse(FourPrices("100", "200", "300", "400"));
    ASSERT_TRUE(prices->ConsumePending());

    prices->ApplyResponse("'curl' is not recognized as an internal or external command");
    prices->ApplyResponse("<html>502 Bad Gateway</html>");
    prices->ApplyResponse("");

    EXPECT_FLOAT_EQ(prices->GetEthBuy(), 100.0f) << "a failed request must not zero the display";
    EXPECT_FLOAT_EQ(prices->GetBtcSell(), 400.0f);
    EXPECT_FALSE(prices->ConsumePending()) << "nothing new arrived, so nothing is pending";
}

TEST_F(CryptoPriceTest, AnAmountMissingFromOneObjectKeepsThePriceThatWasThereBefore)
{
    prices->ApplyResponse(FourPrices("10", "20", "30", "40"));

    prices->ApplyResponse(Object("11") + R"({"data":{"base":"ETH","currency":"USD"}})" +
        Object("33") + Object("44"));

    EXPECT_FLOAT_EQ(prices->GetEthBuy(), 11.0f);
    EXPECT_FLOAT_EQ(prices->GetEthSell(), 20.0f) << "the object without an amount kept the old price";
    EXPECT_FLOAT_EQ(prices->GetBtcBuy(), 33.0f);
    EXPECT_FLOAT_EQ(prices->GetBtcSell(), 44.0f);
}

TEST_F(CryptoPriceTest, NothingIsPendingBeforeAnyResponseArrives)
{
    EXPECT_FALSE(prices->ConsumePending());
    EXPECT_FLOAT_EQ(prices->GetEthBuy(), 0.0f);
}

TEST_F(CryptoPriceTest, WithTheUpdateIntervalAtZeroNoRequestIsEverMade)
{
    // Zero means the feature is off. UpdatePrices has to return without
    // spawning anything, which is also what keeps this test off the network.
    Settings::Get()->crypto_price_update = 0;

    prices->UpdatePrices(/*force=*/true);
    prices->UpdatePrices(/*force=*/false);

    EXPECT_FALSE(prices->ConsumePending());
    EXPECT_FLOAT_EQ(prices->GetEthBuy(), 0.0f);
}
