// The import from the old app (ADR-0026).

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

#include "cli/command_table.h"
#include "cli/commands/command_helpers.h"
#include "cli/commands/commands.h"
#include "cli/context.h"
#include "core/error.h"
#include "importer/import_service.h"
#include "storage/database_contents.h"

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

// "12 accounts, 940 operations, 1 person": the kinds the database has.
std::string ContentsText(const storage::DatabaseContents& contents) {
  const std::array<std::tuple<std::int64_t, std::string_view, std::string_view>,
                   8>
      kinds = {
          {
              {contents.accounts, "account", "accounts"},
              {contents.operations, "operation", "operations"},
              {contents.categories, "category", "categories"},
              {contents.people, "person", "people"},
              {contents.labels, "label", "labels"},
              {contents.currencies, "currency", "currencies"},
              {contents.exchange_rates, "exchange rate", "exchange rates"},
              {contents.settings, "setting", "settings"},
          },
      };
  std::string text;
  for (const auto& [count, one, many] : kinds) {
    if (count > 0) {
      text += text.empty() ? "" : ", ";
      text += Count(static_cast<std::size_t>(count), one, many);
    }
  }
  return text;
}

// Whether the data of a database that is not empty may be deleted
// (ADR-0026 amendment): --replace, else the user's answer; an error when
// nobody can answer.
core::Result<bool> MayReplace(const Context& context, const CommandCall& call,
                              const storage::DatabaseContents& contents) {
  if (call.Option("replace").has_value()) {
    return true;
  }
  if (!context.confirm) {
    return core::MakeError(
        core::ErrorCode::kRuleViolation,
        std::format("the database already has data ({}): add --replace to "
                    "delete it, or import into a new file with --db FILE",
                    ContentsText(contents)));
  }
  return context.confirm(std::format(
      "{} already has data:\n{}.\nDelete all of it and import the backup? "
      "[y/N] ",
      context.database_path.empty() ? std::string("The database")
                                    : context.database_path,
      ContentsText(contents)));
}

// Where the data is kept before it is deleted; none for a database without
// a file.
std::optional<std::string> CopyPath(const Context& context) {
  if (context.database_path.empty() || context.database_path == ":memory:") {
    return std::nullopt;
  }
  return context.database_path +
         std::format(".before-import-{:%Y-%m-%d-%H%M%S}.sqlite", context.now);
}

void RemoveFile(const std::string& path) {
  std::error_code ignored;
  std::filesystem::remove(
      std::filesystem::path(std::u8string(path.begin(), path.end())), ignored);
}

core::Error NothingImported(const core::Error& error) {
  return {
      .code = error.code,
      .message = error.message + "\nNothing was imported.",
  };
}

// Progress on stderr: every kProgressStep documents and the last one.
importer::ImportListener ProgressListener(const Context& context) {
  return {
      .documents =
          [&context, next_told = kProgressStep, told_all = false](
              std::size_t done, std::size_t total) mutable {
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
          [&context] {
            Tell(context, "Checking against the old app's registers ...");
          },
  };
}

// What happens to the data already in the database.
struct Replacement {
  bool delete_data = false;
  std::optional<std::string> copy;  // where it was copied to
};

// A database with data is replaced after a yes, its data copied first
// (ADR-0026 amendment). nullopt: the user said no.
core::Result<std::optional<Replacement>> PrepareReplacement(
    const Context& context, const CommandCall& call) {
  const core::Result<storage::DatabaseContents> contents =
      context.app->Contents();
  if (!contents) {
    return std::unexpected(contents.error());
  }
  if (contents->IsEmpty()) {
    return Replacement{};
  }
  const core::Result<bool> replace = MayReplace(context, call, *contents);
  if (!replace) {
    return std::unexpected(replace.error());
  }
  if (!*replace) {
    return std::nullopt;
  }
  Replacement replacement{.delete_data = true, .copy = CopyPath(context)};
  if (replacement.copy.has_value()) {
    if (core::Status copied = context.app->CopyTo(*replacement.copy); !copied) {
      return std::unexpected(std::move(copied).error());
    }
  }
  return replacement;
}

// All or nothing, the deletion and the report included (ADR-0026, item 2
// and its amendment).
core::Result<importer::ImportSummary> ImportInOneTransaction(
    Context& context, const std::string& xml, const std::string& report_path,
    bool delete_data) {
  const importer::ImportListener listener = ProgressListener(context);
  std::optional<importer::ImportSummary> summary;
  const core::Status imported = context.app->InTransaction([&] -> core::Status {
    if (delete_data) {
      if (core::Status deleted = context.app->DeleteAllData(); !deleted) {
        return deleted;
      }
    }
    core::Result<importer::ImportSummary> result =
        importer::ImportOneCBackup(xml, Target(context), listener);
    if (!result) {
      return std::unexpected(std::move(result).error());
    }
    if (core::Status written =
            WriteTextFile(report_path, result->report.Text());
        !written) {
      return written;
    }
    summary = std::move(*result);
    return {};
  });
  if (!imported) {
    return std::unexpected(imported.error());
  }
  if (!summary.has_value()) {
    return core::MakeError(core::ErrorCode::kStorage,
                           "the import returned no summary");
  }
  return std::move(*summary);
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
  const core::Result<std::optional<Replacement>> replacement =
      PrepareReplacement(context, call);
  if (!replacement) {
    return std::unexpected(NothingImported(replacement.error()));
  }
  if (!replacement->has_value()) {
    return std::string("Nothing was imported.\n");
  }
  const std::optional<std::string>& copy = (*replacement)->copy;

  const core::Result<importer::ImportSummary> summary = ImportInOneTransaction(
      context, *xml, *report_path, (*replacement)->delete_data);
  if (!summary) {
    if (copy.has_value()) {
      RemoveFile(*copy);  // the database is unchanged
    }
    return std::unexpected(NothingImported(summary.error()));
  }
  std::string text = SummaryText(*summary, *report_path);
  if (copy.has_value()) {
    text += std::format("The data that was there before is in {}\n", *copy);
  }
  return text;
}

}  // namespace mymoney::cli::commands
