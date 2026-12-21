#include "importer/import_service.h"

#include <cstddef>
#include <expected>
#include <string_view>
#include <utility>
#include <vector>

#include "core/error.h"
#include "core/strong_id.h"
#include "importer/catalogue_import.h"
#include "importer/catalogue_plan.h"
#include "importer/document_import.h"
#include "importer/document_plan.h"
#include "importer/one_c_backup.h"
#include "importer/register_check.h"

namespace mymoney::importer {
namespace {

// Something of a kind is stored already.
template <typename Repository>
core::Result<bool> HasAny(Repository* repository) {
  return repository->List().transform(
      [](const auto& items) { return !items.empty(); });
}

// ADR-0026, item 2: only into a database without accounts, categories,
// people or labels (then it has no operations either). Currencies, rates and
// settings may be there.
core::Status RequireEmpty(const ImportTarget& target) {
  const std::vector<core::Result<bool>> kinds = {
      HasAny(target.accounts),
      target.accounts->ListDebtAccounts().transform(
          [](const auto& items) { return !items.empty(); }),
      HasAny(target.categories),
      HasAny(target.persons),
      HasAny(target.labels),
  };
  for (const core::Result<bool>& has_any : kinds) {
    if (!has_any) {
      return std::unexpected(has_any.error());
    }
    if (*has_any) {
      return core::MakeError(
          core::ErrorCode::kRuleViolation,
          "the database is not empty: the old app's backup is imported "
          "into a new database file");
    }
  }
  return {};
}

ImportSummary Summarise(const CataloguePlan& catalogues,
                        const DocumentPlan& documents) {
  ImportSummary summary;
  summary.documents = documents.documents;
  summary.operations = documents.operations.size();
  summary.accounts = catalogues.accounts.size();
  for (const PlannedAccount& account : catalogues.accounts) {
    summary.archived += account.archive ? 1 : 0;
  }
  for (const PlannedCategory& category : catalogues.categories) {
    (category.is_group ? summary.groups : summary.categories) += 1;
  }
  summary.people = catalogues.people.size();
  summary.labels = catalogues.labels.size();
  summary.report = MakeReport(catalogues, documents);
  return summary;
}

}  // namespace

core::Result<ImportSummary> ImportOneCBackup(std::string_view xml,
                                             const ImportTarget& target,
                                             const ImportListener& listener) {
  if (core::Status empty = RequireEmpty(target); !empty) {
    return std::unexpected(std::move(empty).error());
  }
  // Everything is planned before anything is written: a backup that does
  // not fit the rules stops here.
  const core::Result<OneCBackup> backup = ReadOneCBackup(xml);
  if (!backup) {
    return std::unexpected(backup.error());
  }
  const core::Result<CataloguePlan> catalogues = PlanCatalogues(*backup);
  if (!catalogues) {
    return std::unexpected(catalogues.error());
  }
  const core::Result<DocumentPlan> documents =
      PlanDocuments(*backup, *catalogues);
  if (!documents) {
    return std::unexpected(documents.error());
  }

  const core::Result<ImportedCatalogues> imported =
      WriteCatalogues(*catalogues, {
                                       .currencies = target.currencies,
                                       .accounts = target.account_service,
                                       .categories = target.category_service,
                                       .people = target.person_service,
                                       .labels = target.label_service,
                                   });
  if (!imported) {
    return std::unexpected(imported.error());
  }
  const core::Result<std::vector<core::OperationId>> written =
      WriteDocuments(*documents, *imported,
                     {
                         .currencies = target.currencies,
                         .operations = target.operation_service,
                         .debts = target.debt_service,
                     },
                     listener.documents);
  if (!written) {
    return std::unexpected(written.error());
  }

  if (listener.checking) {
    listener.checking();
  }
  if (core::Status check =
          CheckRegisters(ReplayRegisters(*backup), *catalogues, *imported,
                         {
                             .currencies = target.currencies,
                             .accounts = target.accounts,
                             .operations = target.operations,
                         });
      !check) {
    return std::unexpected(std::move(check).error());
  }
  // Last: an archived account gets no new operations.
  for (const core::AccountId account : imported->to_archive) {
    if (core::Status archived = target.account_service->Archive(account);
        !archived) {
      return std::unexpected(std::move(archived).error());
    }
  }
  return Summarise(*catalogues, *documents);
}

}  // namespace mymoney::importer
