#include "importer/import_report.h"

#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>

namespace mymoney::importer {
namespace {

// The rules in the order the report lists them.
constexpr std::array kRules = {
    ReportRule::kCatalogue,     ReportRule::kSkipped,
    ReportRule::kRefund,        ReportRule::kUnlinkedRefund,
    ReportRule::kReversalSplit, ReportRule::kIncomeReduced,
    ReportRule::kPaidByPerson,  ReportRule::kWriteOffUsedUp,
    ReportRule::kOppositeKind,
};

std::string_view Title(ReportRule rule) {
  switch (rule) {
    case ReportRule::kCatalogue:
      return "Catalogues changed";
    case ReportRule::kSkipped:
      return "Skipped (changes nothing)";
    case ReportRule::kRefund:
      return "Income on an expense category, imported as a refund";
    case ReportRule::kUnlinkedRefund:
      return "Сторно imported as a refund without a link";
    case ReportRule::kReversalSplit:
      return "Joint Сторно split into a refund and a transfer";
    case ReportRule::kIncomeReduced:
      return "Income reduced by its Сторно";
    case ReportRule::kPaidByPerson:
      return "Expense paid from a person's debt account";
    case ReportRule::kWriteOffUsedUp:
      return "Write-off used up by expenses without a wallet";
    case ReportRule::kOppositeKind:
      return "Negative debt document imported as the opposite kind";
  }
  return "?";
}

std::size_t Count(const ImportReport& report, ReportRule rule) {
  std::size_t count = 0;
  for (const ReportEntry& entry : report.entries) {
    count += entry.rule == rule ? 1 : 0;
  }
  return count;
}

}  // namespace

std::string ImportReport::Summary() const {
  std::string text;
  for (const ReportRule rule : kRules) {
    if (const std::size_t count = Count(*this, rule); count > 0) {
      text += std::format("{}: {}\n", Title(rule), count);
    }
  }
  return text;
}

std::string ImportReport::Text() const {
  std::string text = Summary();
  for (const ReportRule rule : kRules) {
    if (Count(*this, rule) == 0) {
      continue;
    }
    text += std::format("\n{}\n", Title(rule));
    for (const ReportEntry& entry : entries) {
      if (entry.rule != rule) {
        continue;
      }
      text += entry.document.empty()
                  ? std::format("- {}\n", entry.what)
                  : std::format("- {}: {}\n", entry.document, entry.what);
    }
  }
  return text;
}

}  // namespace mymoney::importer
