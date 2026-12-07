#include "storage/sqlite_exchange_rate_repository.h"

#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/check.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "storage/query_helpers.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"
#include "storage/text_mapping.h"

namespace mymoney::storage {
namespace {

constexpr std::string_view kSelect =
    "SELECT currency, date, quote, base, units, value, origin "
    "FROM exchange_rate";

// Reads a row of kSelect and validates it like new input (ADR-0013).
core::Result<core::ExchangeRate> ReadRate(const sqlite::Statement& row) {
  const core::Result<core::CurrencyCode> currency =
      core::CurrencyCode::Parse(row.Column<std::string>(0));
  const core::Result<std::chrono::year_month_day> date =
      DateFromText(row.Column<std::string>(1));
  const core::Result<core::CurrencyCode> quote =
      core::CurrencyCode::Parse(row.Column<std::string>(2));
  const core::Result<core::RateBase> base =
      RateBaseFromText(row.Column<std::string>(3));
  const core::Result<core::RateOrigin> origin =
      RateOriginFromText(row.Column<std::string>(6));
  if (!currency) {
    return std::unexpected(currency.error());
  }
  if (!date) {
    return std::unexpected(date.error());
  }
  if (!quote) {
    return std::unexpected(quote.error());
  }
  if (!base) {
    return std::unexpected(base.error());
  }
  if (!origin) {
    return std::unexpected(origin.error());
  }
  return core::ExchangeRate::Create({
      .currency = *currency,
      .quote = *quote,
      .date = *date,
      .base = *base,
      .units = row.Column<std::int64_t>(4),
      .value = row.Column<std::int64_t>(5),
      .origin = *origin,
  });
}

}  // namespace

SqliteExchangeRateRepository::SqliteExchangeRateRepository(sqlite::Database* db)
    : db_(db) {
  core::Check(db_ != nullptr, "SqliteExchangeRateRepository needs a Database");
}

core::Status SqliteExchangeRateRepository::Put(const core::ExchangeRate& rate) {
  return db_->Run(
      "INSERT INTO exchange_rate "
      "(currency, date, quote, base, units, value, origin) "
      "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7) "
      "ON CONFLICT (currency, date) DO UPDATE SET "
      "quote = excluded.quote, base = excluded.base, units = excluded.units, "
      "value = excluded.value, origin = excluded.origin",
      rate.currency().code(), DateToText(rate.date()), rate.quote().code(),
      RateBaseToText(rate.base()), rate.units(), rate.value(),
      RateOriginToText(rate.origin()));
}

core::Result<std::optional<core::ExchangeRate>>
SqliteExchangeRateRepository::GetLatest(core::CurrencyCode currency,
                                        std::chrono::year_month_day on) {
  core::Result<sqlite::Statement> select =
      db_->Prepare(std::format("{} WHERE currency = ?1 AND date <= ?2 "
                               "ORDER BY date DESC LIMIT 1",
                               kSelect),
                   currency.code(), DateToText(on));
  if (!select) {
    return std::unexpected(std::move(select).error());
  }
  return select->Step().and_then(
      [&](bool has_row) -> core::Result<std::optional<core::ExchangeRate>> {
        if (!has_row) {
          return std::nullopt;
        }
        return ReadRate(*select);
      });
}

core::Result<std::vector<core::ExchangeRate>>
SqliteExchangeRateRepository::List(core::CurrencyCode currency) {
  return internal::QueryAll<core::ExchangeRate>(
      *db_, std::format("{} WHERE currency = ?1 ORDER BY date DESC", kSelect),
      ReadRate, currency.code());
}

}  // namespace mymoney::storage
