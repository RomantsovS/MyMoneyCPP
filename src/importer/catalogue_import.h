#ifndef MYMONEY_IMPORTER_CATALOGUE_IMPORT_H_
#define MYMONEY_IMPORTER_CATALOGUE_IMPORT_H_

#include <map>
#include <vector>

#include "core/account.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/repositories/currency_repository.h"
#include "core/services/account_service.h"
#include "core/services/category_service.h"
#include "core/services/label_service.h"
#include "core/services/person_service.h"
#include "core/strong_id.h"
#include "importer/catalogue_plan.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {

// What the catalogues are written with: the core services, so every
// business rule applies (ADR-0026, item 3).
struct CatalogueServices {
  core::CurrencyRepository* currencies;
  core::AccountService* accounts;
  core::CategoryService* categories;
  core::PersonService* people;
  core::LabelService* labels;
};

// The MyMoney objects the plan became, for the documents.
struct ImportedCatalogues {
  std::map<OneCRef, core::CurrencyCode> currencies;
  std::map<OneCRef, core::Account> accounts;  // by wallet
  std::vector<core::CategoryId> categories;   // as CataloguePlan::categories
  std::map<OneCRef, core::PersonId> people;
  std::map<OneCRef, core::LabelId> labels;
  // Archived once the documents are in: an archived account gets no new
  // operations.
  std::vector<core::AccountId> to_archive;
};

// Writes the plan: adds the currencies that are missing (two decimals; one
// that exists is kept as it is), then the accounts, the groups and
// categories, the people and the labels. The first error stops it; the
// caller's transaction undoes what was written.
[[nodiscard]] core::Result<ImportedCatalogues> WriteCatalogues(
    const CataloguePlan& plan, const CatalogueServices& services);

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_CATALOGUE_IMPORT_H_
