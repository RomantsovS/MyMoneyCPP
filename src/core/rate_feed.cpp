#include "core/rate_feed.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/check.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/exchange_rate.h"

namespace mymoney::core {
namespace {

constexpr std::string_view kSpace = " \t\r\n";
constexpr CurrencyCode kRub("RUB");

// The root elements that tell the feeds apart.
constexpr std::string_view kEcbRoot = "gesmes:Envelope";
constexpr std::string_view kCbrRoot = "ValCurs";

std::string_view Trim(std::string_view text) {
  const std::size_t first = text.find_first_not_of(kSpace);
  if (first == std::string_view::npos) {
    return {};
  }
  const std::size_t last = text.find_last_not_of(kSpace);
  return text.substr(first, last - first + 1);
}

std::unexpected<Error> FeedError(RateFeed feed, std::string_view problem) {
  return MakeError(ErrorCode::kInvalidArgument,
                   std::format("the {} feed {}", RateFeedName(feed), problem));
}

// A start tag or an empty-element tag: <name attributes> or <name ... />.
struct Tag {
  std::string_view name;
  std::string_view attributes;
  std::size_t end;  // the position after its '>'
};

// The next start tag at or after `from`. End tags, the XML declaration and
// <!...> are skipped. The feeds have no comments or CDATA, so a '>' always
// ends a tag.
std::optional<Tag> NextTag(std::string_view xml, std::size_t from) {
  while (true) {
    const std::size_t open = xml.find('<', from);
    if (open == std::string_view::npos) {
      return std::nullopt;
    }
    const std::size_t close = xml.find('>', open);
    if (close == std::string_view::npos) {
      return std::nullopt;
    }
    std::string_view inside = xml.substr(open + 1, close - open - 1);
    from = close + 1;
    if (inside.empty() || inside.starts_with('/') || inside.starts_with('?') ||
        inside.starts_with('!')) {
      continue;
    }
    if (inside.ends_with('/')) {
      inside.remove_suffix(1);
    }
    const std::size_t name_end = inside.find_first_of(kSpace);
    if (name_end == std::string_view::npos) {
      return Tag{.name = inside, .attributes = {}, .end = from};
    }
    return Tag{
        .name = inside.substr(0, name_end),
        .attributes = inside.substr(name_end),
        .end = from,
    };
  }
}

// The value of attribute `name` (quoted with ' or "), or nullopt.
std::optional<std::string_view> Attribute(std::string_view attributes,
                                          std::string_view name) {
  std::size_t pos = 0;
  while (true) {
    pos = attributes.find_first_not_of(kSpace, pos);
    if (pos == std::string_view::npos) {
      return std::nullopt;
    }
    const std::size_t equals = attributes.find('=', pos);
    if (equals == std::string_view::npos) {
      return std::nullopt;
    }
    const std::string_view attribute_name =
        Trim(attributes.substr(pos, equals - pos));
    const std::size_t open = attributes.find_first_not_of(kSpace, equals + 1);
    if (open == std::string_view::npos) {
      return std::nullopt;
    }
    const char quote = attributes.at(open);
    if (quote != '\'' && quote != '"') {
      return std::nullopt;
    }
    const std::size_t close = attributes.find(quote, open + 1);
    if (close == std::string_view::npos) {
      return std::nullopt;
    }
    if (attribute_name == name) {
      return attributes.substr(open + 1, close - open - 1);
    }
    pos = close + 1;
  }
}

// The trimmed text of the first element <name>...</name> in `block`.
std::optional<std::string_view> ElementText(std::string_view block,
                                            std::string_view name) {
  const std::string open = std::format("<{}>", name);
  const std::string close = std::format("</{}>", name);
  const std::size_t start = block.find(open);
  if (start == std::string_view::npos) {
    return std::nullopt;
  }
  const std::size_t text = start + open.size();
  const std::size_t end = block.find(close, text);
  if (end == std::string_view::npos) {
    return std::nullopt;
  }
  return Trim(block.substr(text, end - text));
}

bool AllDigits(std::string_view text) {
  return std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

// "1.0801" (or "52,1234" with a comma) as an integer scaled by 10^8. At most
// 10 whole digits, so the result always fits.
std::optional<std::int64_t> ParseScaled(std::string_view text, char separator) {
  constexpr std::size_t kMaxWholeDigits = 10;
  constexpr std::size_t kDecimals = 8;
  const std::size_t split = text.find(separator);
  const std::string_view whole = text.substr(0, split);
  const std::string_view fraction = split == std::string_view::npos
                                        ? std::string_view()
                                        : text.substr(split + 1);
  if (whole.empty() || whole.size() > kMaxWholeDigits || !AllDigits(whole) ||
      fraction.size() > kDecimals || !AllDigits(fraction) ||
      (split != std::string_view::npos && fraction.empty())) {
    return std::nullopt;
  }
  std::int64_t value = 0;
  for (const char digit : whole) {
    value = (value * 10) + (digit - '0');
  }
  for (std::size_t i = 0; i < kDecimals; ++i) {
    value = (value * 10) + (i < fraction.size() ? fraction.at(i) - '0' : 0);
  }
  return value;
}

// A CBR nominal: 1, 10, 100, ... units.
std::optional<std::int64_t> ParseUnits(std::string_view text) {
  constexpr std::size_t kMaxDigits = 12;
  if (text.empty() || text.size() > kMaxDigits || !AllDigits(text)) {
    return std::nullopt;
  }
  std::int64_t units = 0;
  for (const char digit : text) {
    units = (units * 10) + (digit - '0');
  }
  return units;
}

Result<ParsedFeed> ParseEcb(std::string_view xml) {
  ParsedFeed parsed{.feed = RateFeed::kEcb, .date = {}, .rates = {}};
  bool has_date = false;
  for (std::optional<Tag> tag = NextTag(xml, 0); tag.has_value();
       tag = NextTag(xml, tag->end)) {
    if (tag->name != "Cube") {
      continue;
    }
    if (const auto time = Attribute(tag->attributes, "time")) {
      if (has_date) {
        break;  // a file of several days: only the first (newest) one
      }
      const Result<std::chrono::year_month_day> date = ParseDate(*time);
      if (!date) {
        return FeedError(RateFeed::kEcb,
                         std::format("has the date '{}'", *time));
      }
      parsed.date = *date;
      has_date = true;
      continue;
    }
    const auto code = Attribute(tag->attributes, "currency");
    const auto rate = Attribute(tag->attributes, "rate");
    if (!code.has_value() || !rate.has_value() || !has_date) {
      continue;
    }
    const Result<CurrencyCode> currency = CurrencyCode::Parse(*code);
    if (!currency) {
      continue;
    }
    const std::optional<std::int64_t> value = ParseScaled(*rate, '.');
    if (!value.has_value() || *value == 0) {
      return FeedError(RateFeed::kEcb,
                       std::format("has the rate '{}' for {}", *rate, *code));
    }
    // "1 EUR = value CUR".
    const Result<ExchangeRate> parsed_rate = ExchangeRate::Create({
        .currency = *currency,
        .quote = kRootCurrency,
        .date = parsed.date,
        .base = RateBase::kQuote,
        .units = 1,
        .value = *value,
        .origin = RateOrigin::kEcb,
    });
    if (!parsed_rate) {
      continue;  // EUR itself
    }
    parsed.rates.push_back(*parsed_rate);
  }
  if (!has_date) {
    return FeedError(RateFeed::kEcb, "has no date");
  }
  return parsed;
}

// "05.12.2026" -> 2026-12-05.
Result<std::chrono::year_month_day> ParseCbrDate(std::string_view text) {
  if (text.size() != 10 || text.at(2) != '.' || text.at(5) != '.') {
    return FeedError(RateFeed::kCbr, std::format("has the date '{}'", text));
  }
  const std::string iso = std::format("{}-{}-{}", text.substr(6, 4),
                                      text.substr(3, 2), text.substr(0, 2));
  return ParseDate(iso).or_else([&](const Error& /*error*/) {
    return Result<std::chrono::year_month_day>(
        FeedError(RateFeed::kCbr, std::format("has the date '{}'", text)));
  });
}

// One <Valute> element: "nominal CODE = value RUB". The EUR row is RUB's rate
// against the root: "nominal EUR = value RUB" (ADR-0020).
Result<std::optional<ExchangeRate>> ParseCbrRow(
    std::string_view block, std::chrono::year_month_day date) {
  const auto code = ElementText(block, "CharCode");
  const auto nominal = ElementText(block, "Nominal");
  const auto value_text = ElementText(block, "Value");
  if (!code.has_value() || !nominal.has_value() || !value_text.has_value()) {
    return FeedError(RateFeed::kCbr,
                     "has a currency without code, nominal or value");
  }
  const Result<CurrencyCode> currency = CurrencyCode::Parse(*code);
  if (!currency) {
    return std::nullopt;
  }
  const std::optional<std::int64_t> units = ParseUnits(*nominal);
  const std::optional<std::int64_t> value = ParseScaled(*value_text, ',');
  if (!units.has_value() || *units == 0 || !value.has_value() || *value == 0) {
    return FeedError(RateFeed::kCbr,
                     std::format("has the rate {} {} = '{}' RUB", *nominal,
                                 *code, *value_text));
  }
  const bool is_root = *currency == kRootCurrency;
  return ExchangeRate::Create(
             {
                 .currency = is_root ? kRub : *currency,
                 .quote = is_root ? kRootCurrency : kRub,
                 .date = date,
                 .base = is_root ? RateBase::kQuote : RateBase::kCurrency,
                 .units = *units,
                 .value = *value,
                 .origin = RateOrigin::kCbr,
             })
      .transform([](const ExchangeRate& rate) {
        return std::optional<ExchangeRate>(rate);
      });
}

Result<ParsedFeed> ParseCbr(std::string_view xml) {
  ParsedFeed parsed{.feed = RateFeed::kCbr, .date = {}, .rates = {}};
  bool has_date = false;
  for (std::optional<Tag> tag = NextTag(xml, 0); tag.has_value();
       tag = NextTag(xml, tag->end)) {
    if (tag->name == kCbrRoot) {
      const auto date_text = Attribute(tag->attributes, "Date");
      if (!date_text.has_value()) {
        return FeedError(RateFeed::kCbr, "has no date");
      }
      const Result<std::chrono::year_month_day> date = ParseCbrDate(*date_text);
      if (!date) {
        return std::unexpected(date.error());
      }
      parsed.date = *date;
      has_date = true;
      continue;
    }
    if (tag->name != "Valute" || !has_date) {
      continue;
    }
    const std::size_t end = xml.find("</Valute>", tag->end);
    if (end == std::string_view::npos) {
      return FeedError(RateFeed::kCbr, "ends inside a currency");
    }
    const Result<std::optional<ExchangeRate>> rate =
        ParseCbrRow(xml.substr(tag->end, end - tag->end), parsed.date);
    if (!rate) {
      return std::unexpected(rate.error());
    }
    if (rate->has_value()) {
      parsed.rates.push_back(**rate);
    }
    tag->end = end;
  }
  if (!has_date) {
    return FeedError(RateFeed::kCbr, "has no date");
  }
  return parsed;
}

}  // namespace

std::string_view RateFeedName(RateFeed feed) {
  switch (feed) {
    case RateFeed::kEcb:
      return "ECB";
    case RateFeed::kCbr:
      return "CBR";
  }
  CheckFailed("unknown RateFeed", std::source_location::current());
}

std::string_view RateFeedUrl(RateFeed feed) {
  switch (feed) {
    case RateFeed::kEcb:
      return "https://www.ecb.europa.eu/stats/eurofxref/eurofxref-daily.xml";
    case RateFeed::kCbr:
      return "https://www.cbr.ru/scripts/XML_daily.asp";
  }
  CheckFailed("unknown RateFeed", std::source_location::current());
}

CurrencyCode RateFeedQuote(RateFeed feed) {
  switch (feed) {
    case RateFeed::kEcb:
      return kRootCurrency;
    case RateFeed::kCbr:
      return kRub;
  }
  CheckFailed("unknown RateFeed", std::source_location::current());
}

std::optional<ExchangeRate> ParsedFeed::RateOf(CurrencyCode currency) const {
  const auto it = std::ranges::find(rates, currency, &ExchangeRate::currency);
  if (it == rates.end()) {
    return std::nullopt;
  }
  return *it;
}

Result<RateFeed> DetectRateFeed(std::string_view text) {
  const std::optional<Tag> root = NextTag(text, 0);
  if (root.has_value() && root->name == kEcbRoot) {
    return RateFeed::kEcb;
  }
  if (root.has_value() && root->name == kCbrRoot) {
    return RateFeed::kCbr;
  }
  return MakeError(ErrorCode::kInvalidArgument,
                   "not an exchange rate feed of the ECB or the CBR");
}

Result<ParsedFeed> ParseRateFeed(RateFeed feed, std::string_view text) {
  const Result<RateFeed> detected = DetectRateFeed(text);
  if (!detected.has_value() || *detected != feed) {
    return FeedError(feed, "was expected, but the text is not that feed");
  }
  Result<ParsedFeed> parsed =
      feed == RateFeed::kEcb ? ParseEcb(text) : ParseCbr(text);
  if (parsed.has_value() && parsed->rates.empty()) {
    return FeedError(feed, "has no rates");
  }
  return parsed;
}

}  // namespace mymoney::core
