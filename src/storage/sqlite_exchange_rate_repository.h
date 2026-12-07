#ifndef MYMONEY_STORAGE_SQLITE_EXCHANGE_RATE_REPOSITORY_H_
#define MYMONEY_STORAGE_SQLITE_EXCHANGE_RATE_REPOSITORY_H_

#include <chrono>
#include <optional>
#include <vector>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/repositories/exchange_rate_repository.h"
#include "storage/sqlite/database.h"

namespace mymoney::storage {

class SqliteExchangeRateRepository final : public core::ExchangeRateRepository {
 public:
  // The database is not owned and must outlive the repository.
  explicit SqliteExchangeRateRepository(sqlite::Database* db);

  core::Status Put(const core::ExchangeRate& rate) override;
  core::Result<std::optional<core::ExchangeRate>> GetLatest(
      core::CurrencyCode currency, std::chrono::year_month_day on) override;
  core::Result<std::vector<core::ExchangeRate>> List(
      core::CurrencyCode currency) override;

 private:
  sqlite::Database* db_;
};

}  // namespace mymoney::storage

#endif  // MYMONEY_STORAGE_SQLITE_EXCHANGE_RATE_REPOSITORY_H_
