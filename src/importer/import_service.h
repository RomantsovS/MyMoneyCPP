#ifndef MYMONEY_IMPORTER_IMPORT_SERVICE_H_
#define MYMONEY_IMPORTER_IMPORT_SERVICE_H_

#include <cstddef>
#include <functional>
#include <string_view>

#include "core/error.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/services/account_service.h"
#include "core/services/category_service.h"
#include "core/services/debt_service.h"
#include "core/services/label_service.h"
#include "core/services/operation_service.h"
#include "core/services/person_service.h"
#include "importer/document_import.h"
#include "importer/import_report.h"

namespace mymoney::importer {

// Where the backup is imported to: the repositories the checks read and the
// services everything is written with.
struct ImportTarget {
  core::CurrencyRepository* currencies;
  core::AccountRepository* accounts;
  core::CategoryRepository* categories;
  core::PersonRepository* persons;
  core::LabelRepository* labels;
  core::OperationRepository* operations;
  core::AccountService* account_service;
  core::CategoryService* category_service;
  core::OperationService* operation_service;
  core::PersonService* person_service;
  core::DebtService* debt_service;
  core::LabelService* label_service;
};

// What the import tells its caller while it runs (ADR-0026, item 8).
struct ImportListener {
  ImportProgress documents;        // the 1C documents done, of all
  std::function<void()> checking;  // written; the check begins
};

struct ImportSummary {
  std::size_t documents = 0;   // the 1C documents read
  std::size_t operations = 0;  // the MyMoney operations written
  std::size_t accounts = 0;
  std::size_t archived = 0;
  std::size_t groups = 0;
  std::size_t categories = 0;  // without the groups
  std::size_t people = 0;
  std::size_t labels = 0;
  ImportReport report;
};

// Imports the old app's backup into an empty database (ADR-0026): reads it,
// maps the catalogues and documents, writes them through the core
// services, checks the result against the old app's registers replayed
// from the documents, and archives the wallets no longer used.
//
// Does not open a transaction: the caller runs it in one, so an error -
// a database that is not empty, a backup that does not fit the rules, a
// difference found by the check - leaves the database as it was. Every such
// error is kInvalidArgument or kRuleViolation naming the document,
// account or category.
[[nodiscard]] core::Result<ImportSummary> ImportOneCBackup(
    std::string_view xml, const ImportTarget& target,
    const ImportListener& listener);

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_IMPORT_SERVICE_H_
