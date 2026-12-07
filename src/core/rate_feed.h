#ifndef MYMONEY_CORE_RATE_FEED_H_
#define MYMONEY_CORE_RATE_FEED_H_

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"

namespace mymoney::core {

// The daily exchange rate feeds MyMoney reads (ADR-0020), in the order Auto
// tries them.
enum class RateFeed : std::uint8_t {
  kEcb,  // the European Central Bank: "1 EUR = x CUR"
  kCbr,  // the Central Bank of Russia: "n CUR = x RUB"
};

inline constexpr std::array kAllRateFeeds{RateFeed::kEcb, RateFeed::kCbr};

// The root of every chain: the ECB quotes against it, and the CBR's EUR rate
// links RUB to it (ADR-0020).
inline constexpr CurrencyCode kRootCurrency("EUR");

// "ECB", "CBR" - for messages.
[[nodiscard]] std::string_view RateFeedName(RateFeed feed);
// Where the feed is downloaded from (HTTPS).
[[nodiscard]] std::string_view RateFeedUrl(RateFeed feed);
// The currency every rate of the feed is quoted in: EUR or RUB. RUB's own
// rate, from the CBR feed, is quoted in EUR.
[[nodiscard]] CurrencyCode RateFeedQuote(RateFeed feed);

// One downloaded feed, read into rates as published.
struct ParsedFeed {
  RateFeed feed;
  std::chrono::year_month_day date;
  std::vector<ExchangeRate> rates;

  // The feed's rate of `currency`, if it has one.
  [[nodiscard]] std::optional<ExchangeRate> RateOf(CurrencyCode currency) const;
};

// Which feed `text` is, by its root element; kInvalidArgument if neither.
[[nodiscard]] Result<RateFeed> DetectRateFeed(std::string_view text);

// Reads the XML of a feed. The ECB's rates have a decimal point, the CBR's a
// decimal comma; the CBR's currency names (windows-1251) are not read. Rows
// whose code is not a valid currency code are skipped. kInvalidArgument if
// the text is not such a feed, has no date or no rates, or a value cannot be
// read exactly with 8 decimals.
[[nodiscard]] Result<ParsedFeed> ParseRateFeed(RateFeed feed,
                                               std::string_view text);

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_RATE_FEED_H_
