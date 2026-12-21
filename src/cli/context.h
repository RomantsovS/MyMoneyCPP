#ifndef MYMONEY_CLI_CONTEXT_H_
#define MYMONEY_CLI_CONTEXT_H_

#include <chrono>
#include <functional>
#include <string>
#include <string_view>

#include "core/error.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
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
#include "storage/app_services.h"

namespace mymoney::cli {

// Everything a command may use (ADR-0014). Non-owning pointers, never null:
// the objects live in a storage::AppServices (or in a test fixture).
// Writes go through services (they check the rules); reads may use
// repositories directly.
struct Context {
  core::CurrencyRepository* currencies;
  core::AccountRepository* accounts;
  core::CategoryRepository* categories;
  core::OperationRepository* operations;
  core::ExchangeRateRepository* rates;
  core::PersonRepository* persons;
  core::LabelRepository* labels;

  core::AccountService* account_service;
  core::CategoryService* category_service;
  core::OperationService* operation_service;
  core::BalanceService* balance_service;
  core::ConversionService* conversion_service;
  core::RateService* rate_service;
  core::RateUpdateService* rate_update_service;
  core::RefundService* refund_service;
  core::PersonService* person_service;
  core::DebtService* debt_service;
  core::LabelService* label_service;
  core::ReportService* report_service;

  // "Today" for commands without --date; injected so tests are repeatable.
  std::chrono::year_month_day today;

  // The database itself: one transaction for a whole command, what it
  // holds, emptying and copying it (the import, ADR-0026).
  storage::AppServices* app;
  // Asks the user a yes/no question on the terminal - main reads the answer
  // from stdin. Empty when stdin is not a terminal: nobody can answer.
  std::function<bool(std::string_view question)> confirm;
  // The local date and time, for file names (the import's copy).
  std::chrono::local_seconds now;
  // Where a long command tells how far it is - main prints it on stderr;
  // may be empty.
  std::function<void(std::string_view)> progress;
  // The database file, for files kept next to it (the import report); ""
  // if unknown.
  std::string database_path;
};

// A context for the services of `app`, which must outlive it.
inline Context MakeContext(storage::AppServices& app,
                           std::chrono::year_month_day today) {
  return {
      .currencies = app.currencies(),
      .accounts = app.accounts(),
      .categories = app.categories(),
      .operations = app.operations(),
      .rates = app.rates(),
      .persons = app.persons(),
      .labels = app.labels(),
      .account_service = app.account_service(),
      .category_service = app.category_service(),
      .operation_service = app.operation_service(),
      .balance_service = app.balance_service(),
      .conversion_service = app.conversion_service(),
      .rate_service = app.rate_service(),
      .rate_update_service = app.rate_update_service(),
      .refund_service = app.refund_service(),
      .person_service = app.person_service(),
      .debt_service = app.debt_service(),
      .label_service = app.label_service(),
      .report_service = app.report_service(),
      .today = today,
      .app = &app,
      .confirm = {},
      .now = {},
      .progress = {},
      .database_path = {},
  };
}

}  // namespace mymoney::cli

#endif  // MYMONEY_CLI_CONTEXT_H_
