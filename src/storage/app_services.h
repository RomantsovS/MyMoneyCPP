#ifndef MYMONEY_STORAGE_APP_SERVICES_H_
#define MYMONEY_STORAGE_APP_SERVICES_H_

#include <expected>
#include <functional>
#include <string>
#include <utility>

#include "core/error.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/repositories/setting_repository.h"
#include "core/services/account_service.h"
#include "core/services/balance_service.h"
#include "core/services/category_service.h"
#include "core/services/conversion_service.h"
#include "core/services/debt_service.h"
#include "core/services/label_service.h"
#include "core/services/operation_service.h"
#include "core/services/person_service.h"
#include "core/services/rate_service.h"
#include "core/services/rate_update_service.h"
#include "core/services/refund_service.h"
#include "core/services/report_service.h"
#include "storage/database_contents.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite/transaction.h"
#include "storage/sqlite_account_repository.h"
#include "storage/sqlite_category_repository.h"
#include "storage/sqlite_currency_repository.h"
#include "storage/sqlite_exchange_rate_repository.h"
#include "storage/sqlite_label_repository.h"
#include "storage/sqlite_operation_repository.h"
#include "storage/sqlite_person_repository.h"
#include "storage/sqlite_setting_repository.h"

namespace mymoney::storage {

// The shared part of both composition roots, the CLI and the Qt app
// (ADR-0016): owns the database connection and wires the SQLite repositories
// into the core services. Members are declared in dependency order, so they
// are created in that order and destroyed in reverse.
// Not copyable or movable: its members point to each other.
class AppServices {
 public:
  explicit AppServices(sqlite::Database db) : db_(std::move(db)) {}

  AppServices(const AppServices&) = delete;
  AppServices& operator=(const AppServices&) = delete;
  AppServices(AppServices&&) = delete;
  AppServices& operator=(AppServices&&) = delete;
  ~AppServices() = default;

  // Non-owning pointers, never null, valid as long as this object lives.
  core::CurrencyRepository* currencies() { return &currencies_; }
  core::AccountRepository* accounts() { return &accounts_; }
  core::CategoryRepository* categories() { return &categories_; }
  core::OperationRepository* operations() { return &operations_; }
  core::PersonRepository* persons() { return &persons_; }
  core::LabelRepository* labels() { return &labels_; }
  core::ExchangeRateRepository* rates() { return &rates_; }
  core::SettingRepository* settings() { return &settings_; }

  core::AccountService* account_service() { return &account_service_; }
  core::CategoryService* category_service() { return &category_service_; }
  core::OperationService* operation_service() { return &operation_service_; }
  core::BalanceService* balance_service() { return &balance_service_; }
  core::PersonService* person_service() { return &person_service_; }
  core::DebtService* debt_service() { return &debt_service_; }
  core::LabelService* label_service() { return &label_service_; }
  core::RefundService* refund_service() { return &refund_service_; }
  core::ReportService* report_service() { return &report_service_; }
  core::RateService* rate_service() { return &rate_service_; }
  core::RateUpdateService* rate_update_service() {
    return &rate_update_service_;
  }
  core::ConversionService* conversion_service() { return &conversion_service_; }

  // Runs `work` as one transaction (ADR-0026): the repositories' own
  // transactions become savepoints in it, and an error from `work` or from
  // the commit undoes all of it.
  [[nodiscard]] core::Status InTransaction(
      const std::function<core::Status()>& work) {
    core::Result<sqlite::Transaction> transaction =
        sqlite::Transaction::Begin(db_);
    if (!transaction) {
      return std::unexpected(std::move(transaction).error());
    }
    if (core::Status status = work(); !status) {
      return status;
    }
    return transaction->Commit();
  }

  // Replacing the database's data (ADR-0026 amendment): see
  // storage/database_contents.h.
  [[nodiscard]] core::Result<DatabaseContents> Contents() {
    return CountContents(db_);
  }
  [[nodiscard]] core::Status DeleteAllData() {
    return storage::DeleteAllData(db_);
  }
  [[nodiscard]] core::Status CopyTo(const std::string& path) {
    return CopyDatabase(db_, path);
  }

 private:
  sqlite::Database db_;

  SqliteCurrencyRepository currencies_{&db_};
  SqliteAccountRepository accounts_{&db_};
  SqliteCategoryRepository categories_{&db_};
  SqliteOperationRepository operations_{&db_};
  SqlitePersonRepository persons_{&db_};
  SqliteLabelRepository labels_{&db_};
  SqliteExchangeRateRepository rates_{&db_};
  SqliteSettingRepository settings_{&db_};

  core::AccountService account_service_{&currencies_, &accounts_};
  core::CategoryService category_service_{&categories_};
  core::OperationService operation_service_{&accounts_, &categories_,
                                            &operations_, &persons_, &labels_};
  core::BalanceService balance_service_{&accounts_, &operations_};
  core::PersonService person_service_{&persons_, &accounts_, &operations_};
  core::DebtService debt_service_{&persons_, &accounts_, &currencies_};
  core::LabelService label_service_{&labels_};
  core::RefundService refund_service_{&operations_};
  core::ReportService report_service_{&categories_, &operations_};
  core::ConversionService conversion_service_{&currencies_, &rates_};
  core::RateService rate_service_{&currencies_, &rates_};
  core::RateUpdateService rate_update_service_{&currencies_, &rates_,
                                               &settings_};
};

}  // namespace mymoney::storage

#endif  // MYMONEY_STORAGE_APP_SERVICES_H_
