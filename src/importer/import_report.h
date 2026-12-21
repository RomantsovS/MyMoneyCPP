#ifndef MYMONEY_IMPORTER_IMPORT_REPORT_H_
#define MYMONEY_IMPORTER_IMPORT_REPORT_H_

// The import report (ADR-0026, item 7): everything that is not imported
// one-to-one, for the user to check.

#include <cstdint>
#include <string>
#include <vector>

namespace mymoney::importer {

enum class ReportRule : std::uint8_t {
  kCatalogue,       // a catalogue entry split, merged, renamed, archived...
  kSkipped,         // a document that changes no balance and no report
  kRefund,          // a Доход on an expense category: a refund there
  kUnlinkedRefund,  // a Сторно that cannot be linked to its expense
  kReversalSplit,   // a joint Сторно: a refund and a transfer
  kIncomeReduced,   // an income reduced by its Сторно
  kPaidByPerson,    // an expense paid from a person's debt account
  kWriteOffUsedUp,  // a write-off that paid the expenses without a wallet
  kOppositeKind,    // a debt document with a negative amount
};

struct ReportEntry {
  ReportRule rule = ReportRule::kCatalogue;
  // The 1C document: "2020-01-05 Расход 1500.00 RUB 'Card' «Lunch»";
  // empty for a catalogue entry.
  std::string document;
  std::string what;  // what happened to it

  friend bool operator==(const ReportEntry&, const ReportEntry&) = default;
};

struct ImportReport {
  std::vector<ReportEntry> entries;

  // "Skipped (changes nothing): 16" - one line per rule that occurs, in the
  // order of ReportRule.
  [[nodiscard]] std::string Summary() const;
  // The summary, then every entry grouped by rule: the text file.
  [[nodiscard]] std::string Text() const;

  friend bool operator==(const ImportReport&, const ImportReport&) = default;
};

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_IMPORT_REPORT_H_
