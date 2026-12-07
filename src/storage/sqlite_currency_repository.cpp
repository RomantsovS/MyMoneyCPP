#include "storage/sqlite_currency_repository.h"

#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "storage/query_helpers.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/statement.h"
#include "storage/text_mapping.h"

namespace mymoney::storage {
namespace {

constexpr std::string_view kSelect =
    "SELECT code, minor_digits, rate_source FROM currency";

// Reads a row (code, minor_digits, rate_source) and validates it like new
// input (ADR-0013).
core::Result<core::Currency> ReadCurrency(const sqlite::Statement& row) {
  const auto minor_digits = row.Column<std::int64_t>(1);
  if (minor_digits < 0 || minor_digits > std::numeric_limits<int>::max()) {
    return core::MakeError(core::ErrorCode::kStorage,
                           "invalid minor_digits in the database");
  }
  const core::Result<core::RateSource> rate_source =
      RateSourceFromText(row.Column<std::string>(2));
  if (!rate_source) {
    return std::unexpected(rate_source.error());
  }
  return core::CurrencyCode::Parse(row.Column<std::string>(0))
      .and_then([&](core::CurrencyCode code) {
        return core::Currency::Create(code, static_cast<int>(minor_digits),
                                      *rate_source);
      });
}

std::string NotFoundMessage(core::CurrencyCode code) {
  return std::format("unknown currency {}", code.code());
}

}  // namespace

SqliteCurrencyRepository::SqliteCurrencyRepository(sqlite::Database* db)
    : db_(db) {
  core::Check(db_ != nullptr, "SqliteCurrencyRepository needs a Database");
}

core::Status SqliteCurrencyRepository::Add(const core::Currency& currency) {
  // Checked explicitly so the caller gets kRuleViolation, not a raw
  // "UNIQUE constraint failed" storage error.
  if (Get(currency.code()).has_value()) {
    return core::MakeError(
        core::ErrorCode::kRuleViolation,
        std::format("currency {} already exists", currency.code().code()));
  }
  return db_->Run(
      "INSERT INTO currency (code, minor_digits, rate_source) "
      "VALUES (?1, ?2, ?3)",
      currency.code().code(), currency.minor_digits(),
      RateSourceToText(currency.rate_source()));
}

core::Result<core::Currency> SqliteCurrencyRepository::Get(
    core::CurrencyCode code) {
  return internal::QueryOne(*db_, std::format("{} WHERE code = ?1", kSelect),
                            NotFoundMessage(code), ReadCurrency, code.code());
}

core::Result<std::vector<core::Currency>> SqliteCurrencyRepository::List() {
  return internal::QueryAll<core::Currency>(
      *db_, std::format("{} ORDER BY code", kSelect), ReadCurrency);
}

core::Status SqliteCurrencyRepository::SetRateSource(core::CurrencyCode code,
                                                     core::RateSource source) {
  return db_
      ->Run("UPDATE currency SET rate_source = ?2 WHERE code = ?1", code.code(),
            RateSourceToText(source))
      .and_then([&] -> core::Status {
        if (db_->ChangedRows() == 0) {
          return core::MakeError(core::ErrorCode::kNotFound,
                                 NotFoundMessage(code));
        }
        return {};
      });
}

}  // namespace mymoney::storage
