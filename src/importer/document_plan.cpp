#include "importer/document_plan.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "core/amount_text.h"
#include "core/category.h"
#include "core/currency_code.h"
#include "core/date_text.h"
#include "core/error.h"
#include "core/operation.h"
#include "importer/catalogue_plan.h"
#include "importer/import_report.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {
namespace {

using core::CategoryKind;
using core::OperationType;

std::string Amount(OneCAmount amount) {
  return core::FormatAmount(amount.hundredths, 2);
}

std::string_view TypeName(const OneCOperation& operation) {
  switch (operation.type) {
    case OneCOperationType::kExpense:
      return "Расход";
    case OneCOperationType::kIncome:
      return "Доход";
    case OneCOperationType::kTransfer:
      return "Перевод";
    case OneCOperationType::kReversal:
      return "Сторно";
    case OneCOperationType::kDebt:
      break;
  }
  switch (operation.debt_type) {
    case OneCDebtType::kDebit:
      return "Долги · Дебет";
    case OneCDebtType::kCredit:
      return "Долги · Кредит";
    case OneCDebtType::kWriteOff:
      return "Долги · Списание";
    case OneCDebtType::kAccrual:
      return "Долги · Зачисление";
    case OneCDebtType::kOffset:
      return "Долги · Взаимозачет";
    case OneCDebtType::kNone:
      break;
  }
  return "Долги";
}

// The Долги entry of a joint Расход's posting: what the person owes you
// more (+СуммаДолг) or less (-СуммаДолг).
std::int64_t JointDebt(const OneCOperation& operation) {
  const std::int64_t paid = operation.amount.hundredths;
  const std::int64_t debt = operation.debt_amount.hundredths;
  return operation.joint_amount.hundredths - paid >= debt ? -debt : debt;
}

// One document in the import order.
struct Document {
  OneCDateTime date;
  bool reversal = false;  // a Сторно comes after its original's day and time
  std::size_t order = 0;  // the backup's order
  const OneCOpeningBalance* opening = nullptr;
  const OneCOperation* operation = nullptr;

  [[nodiscard]] auto Key() const { return std::tie(date, reversal, order); }
};

class DocumentPlanner {
 public:
  DocumentPlanner(const OneCBackup& backup, const CataloguePlan& catalogues)
      : backup_(&backup), catalogues_(&catalogues) {
    for (const PlannedAccount& account : catalogues.accounts) {
      wallets_.emplace(account.wallet, &account);
    }
    for (const PlannedNamedItem& person : catalogues.people) {
      people_.emplace(person.ref, person.name);
    }
    for (const PlannedNamedItem& label : catalogues.labels) {
      labels_.insert(label.ref);
    }
    for (const OneCCategory& category : backup.categories) {
      categories_.emplace(category.ref, &category);
    }
    for (const OneCOperation& operation : backup.operations) {
      operations_.emplace(operation.ref, &operation);
    }
  }

  [[nodiscard]] core::Result<DocumentPlan> Plan() {
    if (core::Status status = FindReductions().and_then(
            [&] { return FindWriteOffsForWalletlessExpenses(); });
        !status) {
      return std::unexpected(std::move(status).error());
    }
    const std::vector<Document> documents = InImportOrder();
    plan_.documents = documents.size();
    for (std::size_t i = 0; i < documents.size(); ++i) {
      document_ = i;
      const Document& document = documents.at(i);
      core::Status status = document.opening != nullptr
                                ? PlanOpening(*document.opening)
                                : PlanOperation(*document.operation);
      if (!status) {
        return std::unexpected(std::move(status).error());
      }
    }
    return std::move(plan_);
  }

 private:
  // --- Lookups ---------------------------------------------------------------

  [[nodiscard]] std::vector<Document> InImportOrder() const {
    std::vector<Document> documents;
    documents.reserve(backup_->opening_balances.size() +
                      backup_->operations.size());
    for (const OneCOpeningBalance& opening : backup_->opening_balances) {
      documents.push_back({
          .date = opening.date,
          .reversal = false,
          .order = documents.size(),
          .opening = &opening,
          .operation = nullptr,
      });
    }
    for (const OneCOperation& operation : backup_->operations) {
      documents.push_back({
          .date = operation.date,
          .reversal = operation.type == OneCOperationType::kReversal,
          .order = documents.size(),
          .opening = nullptr,
          .operation = &operation,
      });
    }
    std::ranges::sort(documents, [](const Document& a, const Document& b) {
      return a.Key() < b.Key();
    });
    return documents;
  }

  [[nodiscard]] std::string CurrencyName(const OneCRef& currency) const {
    const auto found = catalogues_->currencies.find(currency);
    return found == catalogues_->currencies.end()
               ? std::string()
               : std::string(found->second.code());
  }

  [[nodiscard]] std::string WalletName(const OneCRef& wallet) const {
    const auto found = wallets_.find(wallet);
    return found == wallets_.end() ? std::string() : found->second->name;
  }

  // "2020-01-05 Расход 1500.00 RUB 'Card' «Lunch»".
  [[nodiscard]] std::string Describe(const OneCOperation& operation) const {
    std::string text =
        std::format("{} {} {}", core::FormatDate(operation.date.date),
                    TypeName(operation), Amount(operation.amount));
    if (const std::string currency = CurrencyName(operation.currency);
        !currency.empty()) {
      text += " " + currency;
    }
    if (!operation.wallet.empty()) {
      text += std::format(" '{}'", WalletName(operation.wallet));
    }
    if (const auto person = people_.find(operation.person);
        person != people_.end()) {
      text += std::format(" @{}", person->second);
    }
    if (!operation.comment.empty()) {
      text += std::format(" «{}»", operation.comment);
    }
    return text;
  }

  [[nodiscard]] std::unexpected<core::Error> Fail(
      const OneCOperation& operation, std::string_view problem) const {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        std::format("the backup: {} ({}): {}", Describe(operation),
                    operation.ref, problem));
  }

  void Note(ReportRule rule, const OneCOperation& operation, std::string what) {
    plan_.report.push_back({
        .rule = rule,
        .document = Describe(operation),
        .what = std::move(what),
    });
  }

  core::Status Skip(const OneCOperation& operation, std::string why) {
    Note(ReportRule::kSkipped, operation, std::move(why));
    return {};
  }

  [[nodiscard]] core::Result<PlannedAccountRef> Wallet(
      const OneCOperation& operation, const OneCRef& wallet) const {
    const auto found = wallets_.find(wallet);
    if (found == wallets_.end()) {
      return Fail(operation, wallet.empty()
                                 ? "it has no wallet"
                                 : "its wallet is not in the backup");
    }
    return PlannedAccountRef{
        .wallet = wallet,
        .person = {},
        .currency = found->second->currency,
    };
  }

  [[nodiscard]] core::Result<PlannedAccountRef> Debt(
      const OneCOperation& operation, const OneCRef& person) const {
    if (!people_.contains(person)) {
      return Fail(operation, person.empty()
                                 ? "it has no person"
                                 : "its person is not in the backup");
    }
    const auto currency = catalogues_->currencies.find(operation.currency);
    if (currency == catalogues_->currencies.end()) {
      return Fail(operation, "it has no currency");
    }
    return PlannedAccountRef{
        .wallet = {},
        .person = person,
        .currency = currency->second,
    };
  }

  [[nodiscard]] core::Result<std::size_t> Category(
      const OneCOperation& operation, CategoryKind kind) const {
    const auto found =
        catalogues_->category_of.find({operation.category, kind});
    if (found == catalogues_->category_of.end()) {
      return Fail(operation, "its category is not imported");
    }
    return found->second;
  }

  [[nodiscard]] core::Result<std::vector<OneCRef>> Labels(
      const OneCOperation& operation) const {
    if (operation.label.empty()) {
      return std::vector<OneCRef>();
    }
    if (!labels_.contains(operation.label)) {
      return Fail(operation, "its label is not in the backup");
    }
    return std::vector<OneCRef>{operation.label};
  }

  // A planned operation of `operation` with its date, comment and labels.
  [[nodiscard]] core::Result<PlannedOperation> Start(
      const OneCOperation& operation, OperationType type,
      PlannedAccountRef account, OneCAmount amount) const {
    return Labels(operation).transform([&](std::vector<OneCRef> labels) {
      return PlannedOperation{
          .document = document_,
          .source = Describe(operation),
          .type = type,
          .date = operation.date.date,
          .account = std::move(account),
          .amount = amount,
          .category = std::nullopt,
          .to = std::nullopt,
          .amount_in = OneCAmount(),
          .share_person = OneCRef(),
          .share = OneCAmount(),
          .refund_of = std::nullopt,
          .comment = operation.comment,
          .labels = std::move(labels),
      };
    });
  }

  core::Status Add(const OneCOperation& operation,
                   core::Result<PlannedOperation> planned) {
    if (!planned) {
      return std::unexpected(std::move(planned).error());
    }
    planned_index_[operation.ref] = plan_.operations.size();
    plan_.operations.push_back(std::move(*planned));
    return {};
  }

  // An operation with one account and a category: an expense, an income or
  // a refund.
  core::Status AddSimple(const OneCOperation& operation, OperationType type,
                         const core::Result<PlannedAccountRef>& account,
                         OneCAmount amount,
                         const core::Result<std::size_t>& category) {
    if (!account) {
      return std::unexpected(account.error());
    }
    if (!category) {
      return std::unexpected(category.error());
    }
    core::Result<PlannedOperation> planned =
        Start(operation, type, *account, amount);
    if (planned) {
      planned->category = *category;
    }
    return Add(operation, std::move(planned));
  }

  core::Status AddTransfer(const OneCOperation& operation,
                           const core::Result<PlannedAccountRef>& from,
                           OneCAmount out,
                           const core::Result<PlannedAccountRef>& to,
                           OneCAmount in) {
    if (!from || !to) {
      return std::unexpected(!from ? from.error() : to.error());
    }
    core::Result<PlannedOperation> planned =
        Start(operation, OperationType::kTransfer, *from, out);
    if (planned) {
      planned->to = *to;
      planned->amount_in = in;
    }
    return Add(operation, std::move(planned));
  }

  // --- Before the documents ------------------------------------------------

  [[nodiscard]] static bool Counts(const OneCOperation& operation) {
    return operation.posted && !operation.deleted;
  }

  // A Сторно of a Доход reduces that income (ADR-0026, item 5).
  core::Status FindReductions() {
    for (const OneCOperation& operation : backup_->operations) {
      if (!Counts(operation) ||
          operation.type != OneCOperationType::kReversal) {
        continue;
      }
      const auto basis = operations_.find(operation.basis);
      if (basis == operations_.end() ||
          basis->second->type != OneCOperationType::kIncome) {
        continue;
      }
      if (basis->second->wallet != operation.wallet) {
        return Fail(operation,
                    "a Сторно of an income on another wallet cannot reduce it");
      }
      Reduction& reduction = reductions_[operation.basis];
      reduction.amount.hundredths += operation.amount.hundredths;
      reduction.text += std::format(
          "{}reduced by {} (Сторно on {})", reduction.text.empty() ? "" : "; ",
          Amount(operation.amount), core::FormatDate(operation.date.date));
    }
    return {};
  }

  [[nodiscard]] static bool IsWalletless(const OneCOperation& operation) {
    return operation.type == OneCOperationType::kExpense && !operation.joint &&
           operation.wallet.empty() && operation.amount.hundredths > 0;
  }

  // Expenses without a wallet are paid by the same day's write-off without
  // a category that they add up to (ADR-0026, item 5).
  core::Status FindWriteOffsForWalletlessExpenses() {
    // (day, currency) -> the expenses and their sum.
    std::map<std::pair<std::chrono::year_month_day, OneCRef>,
             std::pair<std::vector<const OneCOperation*>, std::int64_t>>
        days;
    for (const OneCOperation& operation : backup_->operations) {
      if (Counts(operation) && IsWalletless(operation)) {
        auto& [expenses, sum] = days[{operation.date.date, operation.currency}];
        expenses.push_back(&operation);
        sum += operation.amount.hundredths;
      }
    }
    for (const auto& [day, expenses] : days) {
      const OneCOperation* write_off = nullptr;
      for (const OneCOperation& operation : backup_->operations) {
        if (Counts(operation) && operation.type == OneCOperationType::kDebt &&
            operation.debt_type == OneCDebtType::kWriteOff &&
            operation.category.empty() && operation.date.date == day.first &&
            operation.currency == day.second &&
            operation.amount.hundredths == expenses.second &&
            !used_write_offs_.contains(operation.ref)) {
          write_off = &operation;
          break;
        }
      }
      if (write_off == nullptr) {
        return Fail(*expenses.first.front(),
                    "it has no wallet, and no write-off of that day adds up "
                    "to the expenses without a wallet");
      }
      used_write_offs_.insert(write_off->ref);
      for (const OneCOperation* expense : expenses.first) {
        walletless_payer_.emplace(expense->ref, write_off->person);
      }
    }
    return {};
  }

  // --- The documents ---------------------------------------------------------

  core::Status PlanOpening(const OneCOpeningBalance& opening) {
    // An opening balance is described like an operation.
    OneCOperation as_operation;
    as_operation.ref = opening.ref;
    as_operation.date = opening.date;
    as_operation.type = OneCOperationType::kIncome;
    as_operation.wallet = opening.wallet;
    as_operation.amount = opening.amount;
    as_operation.comment = opening.comment;
    if (!opening.posted || opening.deleted) {
      return Skip(as_operation,
                  "an opening balance marked for deletion or "
                  "not posted");
    }
    if (opening.amount.hundredths == 0) {
      return Skip(as_operation, "an opening balance of zero");
    }
    if (opening.amount.hundredths < 0) {
      return Fail(as_operation, "a negative opening balance");
    }
    return AddSimple(as_operation, OperationType::kIncome,
                     Wallet(as_operation, opening.wallet), opening.amount,
                     catalogues_->opening_balance);
  }

  core::Status PlanOperation(const OneCOperation& operation) {
    if (operation.deleted) {
      return Skip(operation, "marked for deletion");
    }
    if (!operation.posted) {
      return Skip(operation, "not posted");
    }
    switch (operation.type) {
      case OneCOperationType::kExpense:
        return operation.joint ? PlanJointExpense(operation)
                               : PlanExpense(operation);
      case OneCOperationType::kIncome:
        return PlanIncome(operation);
      case OneCOperationType::kTransfer:
        return PlanTransfer(operation);
      case OneCOperationType::kDebt:
        return PlanDebt(operation);
      case OneCOperationType::kReversal:
        return PlanReversal(operation);
    }
    return Fail(operation, "an unknown type");
  }

  core::Status PlanExpense(const OneCOperation& operation) {
    if (operation.amount.hundredths == 0) {
      return Skip(operation, "an expense of zero");
    }
    if (operation.amount.hundredths < 0) {
      return Fail(operation, "a negative expense");
    }
    const core::Result<std::size_t> category =
        Category(operation, CategoryKind::kExpense);
    if (!operation.wallet.empty()) {
      return AddSimple(operation, OperationType::kExpense,
                       Wallet(operation, operation.wallet), operation.amount,
                       category);
    }
    const OneCRef& person = walletless_payer_.at(operation.ref);
    const core::Result<PlannedAccountRef> debt = Debt(operation, person);
    if (debt) {
      Note(ReportRule::kPaidByPerson, operation,
           std::format("it has no wallet: paid from {}'s debt account, as the "
                       "same day's write-off without a category",
                       people_.at(person)));
    }
    return AddSimple(operation, OperationType::kExpense, debt, operation.amount,
                     category);
  }

  core::Status PlanJointExpense(const OneCOperation& operation) {
    const std::int64_t paid = operation.amount.hundredths;
    const std::int64_t debt = operation.debt_amount.hundredths;
    if (paid == 0 && debt == 0) {
      return Skip(operation, "a joint expense with no amounts");
    }
    if (paid < 0 || debt < 0) {
      return Fail(operation, "a joint expense with a negative amount");
    }
    const core::Result<std::size_t> category =
        Category(operation, CategoryKind::kExpense);
    if (debt == 0 || operation.person.empty()) {
      if (debt != 0) {
        return Fail(operation, "a joint expense with a debt but no person");
      }
      return AddSimple(operation, OperationType::kExpense,
                       Wallet(operation, operation.wallet), operation.amount,
                       category);
    }
    if (paid == 0 && JointDebt(operation) < 0) {
      Note(ReportRule::kPaidByPerson, operation,
           std::format("the person paid it: an expense of {} from their debt "
                       "account",
                       Amount(operation.debt_amount)));
      return AddSimple(operation, OperationType::kExpense,
                       Debt(operation, operation.person), operation.debt_amount,
                       category);
    }
    if (paid == 0 || JointDebt(operation) < 0 || debt > paid) {
      return Fail(operation,
                  "a joint expense whose entries are not an expense with a "
                  "share");
    }
    const core::Result<PlannedAccountRef> wallet =
        Wallet(operation, operation.wallet);
    const core::Result<PlannedAccountRef> debt_account =
        Debt(operation, operation.person);
    if (!wallet) {
      return std::unexpected(wallet.error());
    }
    if (!debt_account || !category) {
      return std::unexpected(!debt_account ? debt_account.error()
                                           : category.error());
    }
    if (debt_account->currency != wallet->currency) {
      return Fail(operation, "its currency is not its wallet's");
    }
    core::Result<PlannedOperation> planned =
        Start(operation, OperationType::kExpense, *wallet, operation.amount);
    if (planned) {
      planned->category = *category;
      planned->share_person = operation.person;
      planned->share = operation.debt_amount;
    }
    return Add(operation, std::move(planned));
  }

  core::Status PlanIncome(const OneCOperation& operation) {
    if (operation.joint) {
      return Fail(operation, "a joint income");
    }
    if (operation.amount.hundredths == 0) {
      return Skip(operation, "an income of zero");
    }
    if (operation.amount.hundredths < 0) {
      return Fail(operation, "a negative income");
    }
    OneCAmount amount = operation.amount;
    std::string comment = operation.comment;
    if (const auto reduction = reductions_.find(operation.ref);
        reduction != reductions_.end()) {
      amount.hundredths -= reduction->second.amount.hundredths;
      if (amount.hundredths < 0) {
        return Fail(operation, "its Сторно are more than the income");
      }
      Note(ReportRule::kIncomeReduced, operation,
           amount.hundredths == 0
               ? std::format("{} to zero: not imported", reduction->second.text)
               : std::format("{} to {}", reduction->second.text,
                             Amount(amount)));
      if (amount.hundredths == 0) {
        return {};
      }
      comment += std::format("{}{}", comment.empty() ? "" : " · ",
                             reduction->second.text);
    }
    const std::optional<CategoryKind> kind =
        CategoryKindOf(operation, nullptr, categories_);
    const bool refund = kind == CategoryKind::kExpense;
    if (refund) {
      Note(ReportRule::kRefund, operation,
           "on an expense category: a refund without a link");
    }
    core::Result<PlannedOperation> planned =
        Wallet(operation, operation.wallet)
            .and_then([&](const PlannedAccountRef& wallet) {
              return Start(
                  operation,
                  refund ? OperationType::kRefund : OperationType::kIncome,
                  wallet, amount);
            });
    const core::Result<std::size_t> category = Category(
        operation, refund ? CategoryKind::kExpense : CategoryKind::kIncome);
    if (!category) {
      return std::unexpected(category.error());
    }
    if (planned) {
      planned->category = *category;
      planned->comment = std::move(comment);
    }
    return Add(operation, std::move(planned));
  }

  core::Status PlanTransfer(const OneCOperation& operation) {
    const std::int64_t out = operation.amount.hundredths;
    const std::int64_t in = operation.receiver_amount.hundredths;
    if (operation.wallet == operation.receiver_wallet) {
      return out == in ? Skip(operation, "a transfer from a wallet to itself")
                       : Fail(operation,
                              "a transfer from a wallet to itself that "
                              "changes its balance");
    }
    if (out == 0 && in == 0) {
      return Skip(operation, "a transfer of zero");
    }
    if (out <= 0 || in <= 0) {
      return Fail(operation, "a transfer with an amount that is not positive");
    }
    const core::Result<PlannedAccountRef> from =
        Wallet(operation, operation.wallet);
    const core::Result<PlannedAccountRef> to =
        Wallet(operation, operation.receiver_wallet);
    if (from && to && from->currency == to->currency && out != in) {
      return Fail(operation,
                  "a transfer in one currency with different amounts");
    }
    return AddTransfer(operation, from, operation.amount, to,
                       operation.receiver_amount);
  }

  core::Status PlanDebt(const OneCOperation& operation) {
    OneCDebtType type = operation.debt_type;
    if (type == OneCDebtType::kOffset) {
      return Skip(operation,
                  "a Взаимозачет moves a debt between two labels of one "
                  "person");
    }
    if (operation.amount.hundredths == 0) {
      return Skip(operation, "a debt document of zero");
    }
    OneCAmount amount = operation.amount;
    if (amount.hundredths < 0) {
      amount.hundredths = -amount.hundredths;
      type = Opposite(type);
      Note(ReportRule::kOppositeKind, operation,
           std::format("a negative amount: imported as {} of {}",
                       DebtTypeName(type), Amount(amount)));
    }
    const core::Result<PlannedAccountRef> debt =
        Debt(operation, operation.person);
    switch (type) {
      case OneCDebtType::kDebit:
        return AddTransfer(operation, Wallet(operation, operation.wallet),
                           amount, debt, amount);
      case OneCDebtType::kCredit:
        return AddTransfer(operation, debt, amount,
                           Wallet(operation, operation.wallet), amount);
      case OneCDebtType::kWriteOff:
        if (used_write_offs_.contains(operation.ref)) {
          Note(ReportRule::kWriteOffUsedUp, operation,
               "it paid the same day's expenses without a wallet");
          return {};
        }
        return AddSimple(
            operation, OperationType::kExpense, debt, amount,
            operation.category.empty()
                ? core::Result<std::size_t>(catalogues_->debt_written_off)
                : Category(operation, CategoryKind::kExpense));
      case OneCDebtType::kAccrual:
        return AddSimple(
            operation, OperationType::kIncome, debt, amount,
            operation.category.empty()
                ? core::Result<std::size_t>(catalogues_->debt_credited)
                : Category(operation, CategoryKind::kIncome));
      case OneCDebtType::kOffset:
      case OneCDebtType::kNone:
        break;
    }
    return Fail(operation, "a debt document without a debt type");
  }

  static OneCDebtType Opposite(OneCDebtType type) {
    switch (type) {
      case OneCDebtType::kDebit:
        return OneCDebtType::kCredit;
      case OneCDebtType::kCredit:
        return OneCDebtType::kDebit;
      case OneCDebtType::kWriteOff:
        return OneCDebtType::kAccrual;
      case OneCDebtType::kAccrual:
        return OneCDebtType::kWriteOff;
      case OneCDebtType::kOffset:
      case OneCDebtType::kNone:
        break;
    }
    return type;
  }

  static std::string_view DebtTypeName(OneCDebtType type) {
    switch (type) {
      case OneCDebtType::kDebit:
        return "Дебет";
      case OneCDebtType::kCredit:
        return "Кредит";
      case OneCDebtType::kWriteOff:
        return "Списание";
      case OneCDebtType::kAccrual:
        return "Зачисление";
      case OneCDebtType::kOffset:
      case OneCDebtType::kNone:
        break;
    }
    return "?";
  }

  core::Status PlanReversal(const OneCOperation& operation) {
    const auto found = operations_.find(operation.basis);
    if (found == operations_.end() || !Counts(*found->second)) {
      return Fail(operation, "its original is not in the backup or not posted");
    }
    const OneCOperation& basis = *found->second;
    if (basis.type == OneCOperationType::kIncome) {
      return {};  // FindReductions() reduced the income
    }
    if (basis.type != OneCOperationType::kExpense) {
      return Fail(operation,
                  "a Сторно of something else than an expense or "
                  "an income");
    }
    if (operation.amount.hundredths == 0) {
      return Skip(operation, "a Сторно of zero");
    }
    if (operation.amount.hundredths < 0) {
      return Fail(operation, "a negative Сторно");
    }
    if (operation.joint && !operation.person.empty() &&
        operation.debt_amount.hundredths != 0) {
      return PlanJointReversal(operation);
    }
    const core::Result<PlannedAccountRef> wallet =
        Wallet(operation, operation.wallet);
    const core::Result<std::size_t> category =
        Category(operation, CategoryKind::kExpense);
    if (core::Status status = AddSimple(operation, OperationType::kRefund,
                                        wallet, operation.amount, category);
        !status) {
      return status;
    }
    PlannedOperation& refund = plan_.operations.back();
    const std::string_view unlinked = Unlinkable(refund, basis);
    if (unlinked.empty()) {
      refund.refund_of = planned_index_.at(basis.ref);
    } else {
      Note(ReportRule::kUnlinkedRefund, operation, std::string(unlinked));
    }
    return {};
  }

  // Why `refund` cannot be linked to the expense of `basis`; "" if it can.
  [[nodiscard]] std::string_view Unlinkable(const PlannedOperation& refund,
                                            const OneCOperation& basis) const {
    const auto index = planned_index_.find(basis.ref);
    if (index == planned_index_.end()) {
      return "its expense was not imported";
    }
    const PlannedOperation& expense = plan_.operations.at(index->second);
    if (expense.type != OperationType::kExpense) {
      return "its expense was not imported as an expense";
    }
    if (!expense.share_person.empty()) {
      return "its expense is joint: a refund without a link";
    }
    if (expense.account.currency != refund.account.currency) {
      return "its wallet's currency is not the expense's: a refund without a "
             "link";
    }
    if (expense.category != refund.category) {
      return "its category is not the expense's: a refund without a link";
    }
    return {};
  }

  // A Сторно of a joint expense undoes its entries: the wallet gets the
  // amount back, the category your share, the person's debt goes down.
  core::Status PlanJointReversal(const OneCOperation& operation) {
    const std::int64_t paid = operation.amount.hundredths;
    const std::int64_t debt = operation.debt_amount.hundredths;
    if (JointDebt(operation) < 0 || debt > paid) {
      return Fail(operation,
                  "a joint Сторно whose entries are not a refund and a "
                  "transfer");
    }
    const core::Result<PlannedAccountRef> wallet =
        Wallet(operation, operation.wallet);
    const OneCAmount own{.hundredths = paid - debt};
    Note(ReportRule::kReversalSplit, operation,
         std::format("a refund of {} without a link and a transfer of {} from "
                     "the person's debt account",
                     Amount(own), Amount(operation.debt_amount)));
    if (own.hundredths > 0) {
      if (core::Status status =
              AddSimple(operation, OperationType::kRefund, wallet, own,
                        Category(operation, CategoryKind::kExpense));
          !status) {
        return status;
      }
    }
    return AddTransfer(operation, Debt(operation, operation.person),
                       operation.debt_amount, wallet, operation.debt_amount);
  }

  struct Reduction {
    OneCAmount amount;
    std::string text;
  };

  const OneCBackup* backup_;
  const CataloguePlan* catalogues_;
  std::map<OneCRef, const PlannedAccount*> wallets_;
  std::map<OneCRef, std::string> people_;
  std::set<OneCRef> labels_;
  std::map<OneCRef, const OneCCategory*> categories_;
  std::map<OneCRef, const OneCOperation*> operations_;
  std::map<OneCRef, Reduction> reductions_;
  std::set<OneCRef> used_write_offs_;
  std::map<OneCRef, OneCRef> walletless_payer_;  // expense -> person
  std::map<OneCRef, std::size_t> planned_index_;
  std::size_t document_ = 0;
  DocumentPlan plan_;
};

}  // namespace

core::Result<DocumentPlan> PlanDocuments(const OneCBackup& backup,
                                         const CataloguePlan& catalogues) {
  return DocumentPlanner(backup, catalogues).Plan();
}

ImportReport MakeReport(const CataloguePlan& catalogues,
                        const DocumentPlan& documents) {
  ImportReport report;
  for (const std::string& note : catalogues.notes) {
    report.entries.push_back(
        {.rule = ReportRule::kCatalogue, .document = {}, .what = note});
  }
  report.entries.insert(report.entries.end(), documents.report.begin(),
                        documents.report.end());
  return report;
}

}  // namespace mymoney::importer
