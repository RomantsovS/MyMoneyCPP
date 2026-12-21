#ifndef MYMONEY_IMPORTER_DOCUMENT_IMPORT_H_
#define MYMONEY_IMPORTER_DOCUMENT_IMPORT_H_

#include <cstddef>
#include <functional>
#include <vector>

#include "core/error.h"
#include "core/repositories/currency_repository.h"
#include "core/services/debt_service.h"
#include "core/services/operation_service.h"
#include "core/strong_id.h"
#include "importer/catalogue_import.h"
#include "importer/catalogue_plan.h"
#include "importer/document_plan.h"

namespace mymoney::importer {

// What the documents are written with: the core services, so every
// business rule applies (ADR-0026, item 3).
struct DocumentServices {
  core::CurrencyRepository* currencies;
  core::OperationService* operations;
  core::DebtService* debts;
};

// Called while the documents are written (ADR-0026, item 8): how many of
// the 1C documents are done, of how many.
using ImportProgress = std::function<void(std::size_t done, std::size_t total)>;

// Posts the planned operations in order and returns their ids, in the
// plan's order. Amounts are converted to each currency's minor units; one
// with more decimals than its currency stops it, like any rule a service
// refuses (the error names the 1C document). The caller's transaction undoes
// what was written.
[[nodiscard]] core::Result<std::vector<core::OperationId>> WriteDocuments(
    const DocumentPlan& plan, const ImportedCatalogues& catalogues,
    const DocumentServices& services, const ImportProgress& progress);

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_DOCUMENT_IMPORT_H_
