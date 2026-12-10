// Labels (ADR-0024): label add, rename, archive, delete; labels.

#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "cli/command_table.h"
#include "cli/commands/command_helpers.h"
#include "cli/commands/commands.h"
#include "cli/context.h"
#include "core/error.h"
#include "core/label.h"

namespace mymoney::cli::commands {

// NOLINTNEXTLINE(misc-const-correctness): every handler has the Handler type.
core::Result<std::string> LabelAdd(Context& context, const CommandCall& call) {
  return context.label_service->Create(call.arguments.front())
      .transform([](const core::Label& label) {
        return std::format("Added label '{}'.\n", label.name);
      });
}

core::Result<std::string> LabelRename(Context& context,
                                      const CommandCall& call) {
  return context.labels->GetByName(call.arguments.at(0))
      .and_then([&](const core::Label& label) {
        return context.label_service->Rename(label.id, call.arguments.at(1));
      })
      .transform([&](const core::Label& label) {
        return std::format("Renamed label '{}' to '{}'.\n",
                           call.arguments.at(0), label.name);
      });
}

core::Result<std::string> LabelArchive(Context& context,
                                       const CommandCall& call) {
  return context.labels->GetByName(call.arguments.front())
      .and_then([&](const core::Label& label) {
        return context.label_service->Archive(label.id).transform([&] {
          return std::format(
              "Archived label '{}': its operations keep it, new ones cannot "
              "get it.\n",
              label.name);
        });
      });
}

core::Result<std::string> LabelDelete(Context& context,
                                      const CommandCall& call) {
  return context.labels->GetByName(call.arguments.front())
      .and_then([&](const core::Label& label) {
        return context.label_service->Delete(label.id).transform(
            [&] { return std::format("Deleted label '{}'.\n", label.name); });
      });
}

// labels [--all]: each active label (--all: archived ones too) with the
// number of operations that have it.
// NOLINTNEXTLINE(misc-const-correctness): every handler has the Handler type.
core::Result<std::string> Labels(Context& context, const CommandCall& call) {
  const bool all = call.Option("all").has_value();
  const core::Result<std::vector<core::Label>> labels = context.labels->List();
  if (!labels) {
    return std::unexpected(labels.error());
  }
  TextTable table({
      TextTable::Align::kLeft,   // name
      TextTable::Align::kRight,  // count
      TextTable::Align::kLeft,   // "operations"
      TextTable::Align::kLeft,   // "archived"
  });
  bool any = false;
  for (const core::Label& label : *labels) {
    if (label.archived && !all) {
      continue;
    }
    const core::Result<std::int64_t> count =
        context.labels->CountOperations(label.id);
    if (!count) {
      return std::unexpected(count.error());
    }
    table.AddRow({
        label.name,
        std::format("{}", *count),
        *count == 1 ? "operation" : "operations",
        label.archived ? "archived" : "",
    });
    any = true;
  }
  if (!any) {
    return std::string(labels->empty()
                           ? "No labels yet. Add one with 'label add'.\n"
                           : "No active labels. 'labels --all' shows the "
                             "archived ones.\n");
  }
  return table.Render();
}

}  // namespace mymoney::cli::commands
