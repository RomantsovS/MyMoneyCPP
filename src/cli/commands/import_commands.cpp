// The import from the old app (ADR-0026).

#include <cstddef>
#include <expected>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "cli/command_table.h"
#include "cli/commands/command_helpers.h"
#include "cli/commands/commands.h"
#include "cli/context.h"
#include "core/error.h"
#include "importer/import_service.h"

namespace mymoney::cli::commands {
namespace {

// Progress is told once per this many documents.
constexpr std::size_t kProgressStep = 1000;

// "12 000": digits in groups of three, as ADR-0026 shows the progress.
std::string Grouped(std::size_t number) {
  const std::string digits = std::to_string(number);
  std::string text;
  for (std::size_t i = 0; i < digits.size(); ++i) {
    if (i > 0 && (digits.size() - i) % 3 == 0) {
      text += ' ';
    }
    text += digits.at(i);
  }
  return text;
}

void Tell(const Context& context, std::string_view line) {
  if (context.progress) {
    context.progress(line);
  }
}

// --report FILE, or next to the database (ADR-0026, item 7).
core::Result<std::string> ReportPath(const Context& context,
                                     const CommandCall& call) {
  if (const std::optional<std::string_view> path = call.Option("report")) {
    return std::string(*path);
  }
  if (context.database_path.empty()) {
    return core::MakeError(core::ErrorCode::kInvalidArgument,
                           "give the report's file: --report FILE");
  }
  return context.database_path + ".import.txt";
}

core::Status WriteTextFile(const std::string& path, std::string_view text) {
  std::ofstream file(path, std::ios::binary);
  file << text;
  file.flush();
  if (!file) {
    return core::MakeError(core::ErrorCode::kStorage,
                           std::format("cannot write the file '{}'", path));
  }
  return {};
}

importer::ImportTarget Target(const Context& context) {
  return {
      .currencies = context.currencies,
      .accounts = context.accounts,
      .categories = context.categories,
      .persons = context.persons,
      .labels = context.labels,
      .operations = context.operations,
      .account_service = context.account_service,
      .category_service = context.category_service,
      .operation_service = context.operation_service,
      .person_service = context.person_service,
      .debt_service = context.debt_service,
      .label_service = context.label_service,
  };
}

// "1 account", "3 accounts".
std::string Count(std::size_t count, std::string_view one,
                  std::string_view many) {
  return std::format("{} {}", Grouped(count), count == 1 ? one : many);
}

std::string SummaryText(const importer::ImportSummary& summary,
                        std::string_view report_path) {
  std::string text = std::format(
      "Imported {} of the old app as {}.\n"
      "{} ({} archived), {} in {}, {}, {}.\n"
      "The balances and the report match the old app's registers.\n",
      Count(summary.documents, "document", "documents"),
      Count(summary.operations, "operation", "operations"),
      Count(summary.accounts, "account", "accounts"), summary.archived,
      Count(summary.categories, "category", "categories"),
      Count(summary.groups, "group", "groups"),
      Count(summary.people, "person", "people"),
      Count(summary.labels, "label", "labels"));
  const std::string counts = summary.report.Summary();
  if (counts.empty()) {
    return text + std::format(
                      "Report: {} (empty: nothing was changed on "
                      "the way)\n",
                      report_path);
  }
  text += std::format("Report: {}\n", report_path);
  std::size_t start = 0;
  while (start < counts.size()) {
    const std::size_t end = counts.find('\n', start);
    text += "  " + counts.substr(start, end - start + 1);
    start = end + 1;
  }
  return text;
}

}  // namespace

core::Result<std::string> Import(Context& context, const CommandCall& call) {
  const std::string_view backup_path = call.arguments.front();
  const core::Result<std::string> report_path = ReportPath(context, call);
  if (!report_path) {
    return std::unexpected(report_path.error());
  }
  Tell(context, std::format("Reading {} ...", backup_path));
  const core::Result<std::string> xml = ReadFile(backup_path);
  if (!xml) {
    return std::unexpected(xml.error());
  }

  std::size_t next_told = kProgressStep;
  bool told_all = false;
  const importer::ImportListener listener{
      .documents =
          [&](std::size_t done, std::size_t total) {
            if (told_all || (done < next_told && done != total)) {
              return;
            }
            Tell(context, std::format("Imported {} of {} documents ({}%)",
                                      Grouped(done), Grouped(total),
                                      total == 0 ? 100 : done * 100 / total));
            told_all = done == total;
            next_told = ((done / kProgressStep) + 1) * kProgressStep;
          },
      .checking =
          [&] {
            Tell(context, "Checking against the old app's registers ...");
          },
  };
  std::optional<importer::ImportSummary> summary;
  // All or nothing, the report included (ADR-0026, item 2).
  const core::Status imported = context.in_transaction([&] -> core::Status {
    core::Result<importer::ImportSummary> result =
        importer::ImportOneCBackup(*xml, Target(context), listener);
    if (!result) {
      return std::unexpected(std::move(result).error());
    }
    if (core::Status written =
            WriteTextFile(*report_path, result->report.Text());
        !written) {
      return written;
    }
    summary = std::move(*result);
    return {};
  });
  if (!imported) {
    return core::MakeError(
        imported.error().code,
        imported.error().message + "\nNothing was imported.");
  }
  if (!summary.has_value()) {
    return core::MakeError(core::ErrorCode::kStorage,
                           "the import returned no summary");
  }
  return SummaryText(*summary, *report_path);
}

}  // namespace mymoney::cli::commands
