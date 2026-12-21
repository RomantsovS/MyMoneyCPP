#ifndef MYMONEY_IMPORTER_DOCUMENT_PLAN_H_
#define MYMONEY_IMPORTER_DOCUMENT_PLAN_H_

// What the old app's documents become in MyMoney (ADR-0026, items 5 and 6),
// computed from the backup and the catalogue plan before anything is
// written.

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "core/currency_code.h"
#include "core/error.h"
#include "core/operation.h"
#include "importer/catalogue_plan.h"
#include "importer/import_report.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {

// An account of a planned operation: a wallet's account, or a person's debt
// account in `currency` (created when it is first needed).
struct PlannedAccountRef {
  OneCRef wallet;  // set for your own account
  OneCRef person;  // set for a debt account
  core::CurrencyCode currency;

  friend bool operator==(const PlannedAccountRef&,
                         const PlannedAccountRef&) = default;
};

struct PlannedOperation {
  std::size_t document = 0;  // its 1C document's place in the import order
  std::string source;        // the 1C document as the report shows it
  core::OperationType type = core::OperationType::kExpense;
  std::chrono::year_month_day date{};
  // Pays an expense; gets an income or a refund; sends a transfer.
  PlannedAccountRef account;
  OneCAmount amount;                    // positive, in the account's currency
  std::optional<std::size_t> category;  // CataloguePlan::categories
  // A transfer's receiving account and amount.
  std::optional<PlannedAccountRef> to;
  OneCAmount amount_in;
  // A joint expense's share (ADR-0023): the person and the amount.
  OneCRef share_person;
  OneCAmount share;
  // A linked refund's expense: its index in DocumentPlan::operations.
  std::optional<std::size_t> refund_of;
  std::string comment;
  std::vector<OneCRef> labels;

  friend bool operator==(const PlannedOperation&,
                         const PlannedOperation&) = default;
};

struct DocumentPlan {
  std::size_t documents = 0;  // 1C documents considered, skipped included
  std::vector<PlannedOperation> operations;  // in the import order
  std::vector<ReportEntry> report;

  friend bool operator==(const DocumentPlan&, const DocumentPlan&) = default;
};

// The plan for every document of `backup`, in date order (an original
// before its Сторно). A document that fits no rule of ADR-0026, or whose
// 1C entries cannot be written as balanced MyMoney operations, is
// kInvalidArgument naming the document.
[[nodiscard]] core::Result<DocumentPlan> PlanDocuments(
    const OneCBackup& backup, const CataloguePlan& catalogues);

// The import report: the catalogue notes, then the documents' entries.
[[nodiscard]] ImportReport MakeReport(const CataloguePlan& catalogues,
                                      const DocumentPlan& documents);

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_DOCUMENT_PLAN_H_
