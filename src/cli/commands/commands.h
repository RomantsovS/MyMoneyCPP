#ifndef MYMONEY_CLI_COMMANDS_COMMANDS_H_
#define MYMONEY_CLI_COMMANDS_COMMANDS_H_

// The command handlers, referenced by the command table. Each one checks its
// input, calls services or repositories and returns its output text.

#include <string>

#include "cli/command_table.h"
#include "cli/context.h"
#include "core/error.h"

namespace mymoney::cli::commands {

core::Result<std::string> CurrencyAdd(Context& context,
                                      const CommandCall& call);
core::Result<std::string> CurrencyList(Context& context,
                                       const CommandCall& call);
core::Result<std::string> CurrencySet(Context& context,
                                      const CommandCall& call);

core::Result<std::string> RateList(Context& context, const CommandCall& call);
core::Result<std::string> RateSet(Context& context, const CommandCall& call);
core::Result<std::string> RateImport(Context& context, const CommandCall& call);

core::Result<std::string> AccountAdd(Context& context, const CommandCall& call);
core::Result<std::string> AccountSet(Context& context, const CommandCall& call);
core::Result<std::string> AccountList(Context& context,
                                      const CommandCall& call);
core::Result<std::string> AccountArchive(Context& context,
                                         const CommandCall& call);

core::Result<std::string> GroupAdd(Context& context, const CommandCall& call);
core::Result<std::string> CategoryAdd(Context& context,
                                      const CommandCall& call);
core::Result<std::string> CategoryList(Context& context,
                                       const CommandCall& call);

core::Result<std::string> PersonAdd(Context& context, const CommandCall& call);
core::Result<std::string> PersonRename(Context& context,
                                       const CommandCall& call);
core::Result<std::string> PersonArchive(Context& context,
                                        const CommandCall& call);
core::Result<std::string> People(Context& context, const CommandCall& call);

core::Result<std::string> LabelAdd(Context& context, const CommandCall& call);
core::Result<std::string> LabelRename(Context& context,
                                      const CommandCall& call);
core::Result<std::string> LabelArchive(Context& context,
                                       const CommandCall& call);
core::Result<std::string> LabelDelete(Context& context,
                                      const CommandCall& call);
core::Result<std::string> Labels(Context& context, const CommandCall& call);

core::Result<std::string> Expense(Context& context, const CommandCall& call);
core::Result<std::string> Income(Context& context, const CommandCall& call);
core::Result<std::string> Transfer(Context& context, const CommandCall& call);
core::Result<std::string> Refund(Context& context, const CommandCall& call);

core::Result<std::string> Journal(Context& context, const CommandCall& call);
core::Result<std::string> Report(Context& context, const CommandCall& call);
core::Result<std::string> Balance(Context& context, const CommandCall& call);

// The old app's backup (ADR-0026).
core::Result<std::string> Import(Context& context, const CommandCall& call);

}  // namespace mymoney::cli::commands

#endif  // MYMONEY_CLI_COMMANDS_COMMANDS_H_
