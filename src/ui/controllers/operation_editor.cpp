#include "ui/controllers/operation_editor.h"

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QJSEngine>
#include <QLocale>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtGlobal>

#include "core/account.h"
#include "core/amount_text.h"
#include "core/category.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/rate_ratio.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/services/balance_service.h"
#include "core/services/conversion_service.h"
#include "core/services/operation_service.h"
#include "core/strong_id.h"
#include "core/transfer_amounts.h"
#include "ui/date_convert.h"
#include "ui/money_format.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {
namespace {

std::optional<core::OperationType> TypeFromText(const QString& text) {
  if (text == u"expense") {
    return core::OperationType::kExpense;
  }
  if (text == u"income") {
    return core::OperationType::kIncome;
  }
  if (text == u"transfer") {
    return core::OperationType::kTransfer;
  }
  return std::nullopt;
}

QString TypeTitle(core::OperationType type) {
  switch (type) {
    case core::OperationType::kExpense:
      return OperationEditor::tr("Expense");
    case core::OperationType::kIncome:
      return OperationEditor::tr("Income");
    case core::OperationType::kTransfer:
      return OperationEditor::tr("Transfer");
    case core::OperationType::kRefund:
      return OperationEditor::tr("Refund");
  }
  return {};
}

core::CategoryKind KindOf(core::OperationType type) {
  return type == core::OperationType::kIncome ? core::CategoryKind::kIncome
                                              : core::CategoryKind::kExpense;
}

std::unexpected<core::Error> Incomplete(std::string_view what) {
  return core::MakeError(core::ErrorCode::kInvalidArgument, std::string(what));
}

using enum core::TransferField;

}  // namespace

std::optional<std::int64_t> ParsePositiveAmount(const QString& text,
                                                int minor_digits) {
  const core::Result<std::int64_t> minor_units =
      core::ParseAmount(text.trimmed().toStdString(), minor_digits);
  if (!minor_units || *minor_units <= 0) {
    return std::nullopt;
  }
  return *minor_units;
}

OperationEditor::OperationEditor(const Services& services, TodayFunction today,
                                 QObject* parent)
    : QObject(parent), services_(services), today_(std::move(today)) {
  core::Check(
      services_.accounts != nullptr && services_.categories != nullptr &&
          services_.currencies != nullptr && services_.operations != nullptr &&
          services_.operation_service != nullptr &&
          services_.balance_service != nullptr &&
          services_.conversion_service != nullptr && today_ != nullptr,
      "OperationEditor needs its repositories, services and today");
  date_ = today_();
}

OperationEditor* OperationEditor::create(QQmlEngine* qml_engine,
                                         QJSEngine* /*js_engine*/) {
  return SingletonInstance<OperationEditor>::ForEngine(qml_engine);
}

// --- Properties
// ---------------------------------------------------------------

QString OperationEditor::type() const {
  switch (type_) {
    case core::OperationType::kExpense:
      return QStringLiteral("expense");
    case core::OperationType::kIncome:
      return QStringLiteral("income");
    case core::OperationType::kTransfer:
      return QStringLiteral("transfer");
    case core::OperationType::kRefund:
      return QStringLiteral("refund");
  }
  return {};
}

void OperationEditor::setType(const QString& type) {
  const std::optional<core::OperationType> new_type = TypeFromText(type);
  // An edited operation keeps its type (ADR-0019).
  if (!new_type.has_value() || *new_type == type_ || isEditing()) {
    return;
  }
  type_ = *new_type;
  category_.reset();  // a category belongs to one kind
  if (accounts_chosen_) {
    // The user's own choice stays; a transfer still needs a second account.
    if (type_ == core::OperationType::kTransfer) {
      FillToAccount();
    }
  } else {
    ApplyDefaultAccounts();
  }
  UpdateLinkedFields();
  LoadRecentCategories();
  emit changed();
}

QString OperationEditor::amountText() const {
  return linked_.has_value() ? QString::fromStdString(linked_->Text(kAmountOut))
                             : amount_text_;
}

void OperationEditor::setAmountText(const QString& text) {
  if (text == amountText()) {
    return;
  }
  amount_text_ = text;
  if (linked_.has_value()) {
    linked_->Edit(kAmountOut, text.toStdString());
  }
  emit changed();
}

QString OperationEditor::amountInText() const {
  return linked_.has_value() ? QString::fromStdString(linked_->Text(kAmountIn))
                             : QString();
}

void OperationEditor::setAmountInText(const QString& text) {
  if (linked_.has_value() && text != amountInText()) {
    linked_->Edit(kAmountIn, text.toStdString());
    emit changed();
  }
}

QString OperationEditor::rateText() const {
  return linked_.has_value() ? QString::fromStdString(linked_->Text(kRate))
                             : QString();
}

void OperationEditor::setRateText(const QString& text) {
  if (linked_.has_value() && text != rateText()) {
    linked_->Edit(kRate, text.toStdString());
    emit changed();
  }
}

QString OperationEditor::calculatedField() const {
  if (!linked_.has_value()) {
    return {};
  }
  if (linked_->IsCalculated(kAmountOut)) {
    return QStringLiteral("amount");
  }
  if (linked_->IsCalculated(kAmountIn)) {
    return QStringLiteral("amountIn");
  }
  if (linked_->IsCalculated(kRate)) {
    return QStringLiteral("rate");
  }
  return {};
}

bool OperationEditor::needsAmountIn() const {
  return type_ == core::OperationType::kTransfer && account_.has_value() &&
         to_account_.has_value() &&
         account_->account.currency != to_account_->account.currency;
}

qint64 OperationEditor::accountId() const {
  return account_.has_value() ? account_->account.id.value() : -1;
}

QString OperationEditor::accountName() const {
  return account_.has_value() ? QString::fromStdString(account_->account.name)
                              : QString();
}

QString OperationEditor::currencyCode() const {
  return account_.has_value()
             ? QString::fromUtf8(account_->account.currency.code())
             : QString();
}

qint64 OperationEditor::toAccountId() const {
  return to_account_.has_value() ? to_account_->account.id.value() : -1;
}

QString OperationEditor::toAccountName() const {
  return to_account_.has_value()
             ? QString::fromStdString(to_account_->account.name)
             : QString();
}

QString OperationEditor::toCurrencyCode() const {
  return to_account_.has_value()
             ? QString::fromUtf8(to_account_->account.currency.code())
             : QString();
}

qint64 OperationEditor::categoryId() const {
  return category_.has_value() ? category_->id.value() : -1;
}

QString OperationEditor::categoryName() const {
  return category_.has_value() ? QString::fromStdString(category_->name)
                               : QString();
}

QString OperationEditor::dateText() const {
  return QLocale().toString(ToQDate(date_), QLocale::ShortFormat);
}

bool OperationEditor::isYesterday() const {
  return date_ == std::chrono::year_month_day{std::chrono::sys_days{today_()} -
                                              std::chrono::days{1}};
}

int OperationEditor::year() const { return static_cast<int>(date_.year()); }

int OperationEditor::month() const {
  return static_cast<int>(static_cast<unsigned>(date_.month()));
}

int OperationEditor::day() const {
  return static_cast<int>(static_cast<unsigned>(date_.day()));
}

void OperationEditor::setComment(const QString& comment) {
  if (comment != comment_) {
    comment_ = comment;
    emit changed();
  }
}

bool OperationEditor::valid() const {
  if (!account_.has_value()) {
    return false;
  }
  // Linked fields: a transfer between two accounts in different currencies.
  if (linked_.has_value()) {
    return linked_->amount_out().has_value() &&
           linked_->amount_in().has_value();
  }
  if (!ParsePositiveAmount(amount_text_, account_->minor_digits)) {
    return false;
  }
  if (type_ != core::OperationType::kTransfer) {
    return category_.has_value();
  }
  return to_account_.has_value() &&
         to_account_->account.id != account_->account.id;
}

// --- Actions
// ------------------------------------------------------------------

void OperationEditor::startNew() {
  type_ = core::OperationType::kExpense;
  amount_text_.clear();
  linked_.reset();
  linked_currencies_.reset();
  category_.reset();
  date_ = today_();
  comment_.clear();
  error_text_.clear();
  warning_text_.clear();
  saved_text_.clear();
  accounts_chosen_ = false;
  operation_id_.reset();
  ApplyDefaultAccounts();
  UpdateLinkedFields();
  LoadRecentCategories();
  emit changed();
}

void OperationEditor::chooseAccount(qint64 account_id) {
  std::optional<ChosenAccount> account =
      LoadAccount(core::AccountId(account_id));
  if (!account.has_value() || account->account.archived) {
    return;
  }
  account_ = std::move(account);
  accounts_chosen_ = true;
  UpdateLinkedFields();
  emit changed();
}

void OperationEditor::chooseToAccount(qint64 account_id) {
  std::optional<ChosenAccount> account =
      LoadAccount(core::AccountId(account_id));
  if (!account.has_value() || account->account.archived) {
    return;
  }
  to_account_ = std::move(account);
  accounts_chosen_ = true;
  UpdateLinkedFields();
  emit changed();
}

void OperationEditor::chooseCategory(qint64 category_id) {
  core::Result<core::Category> category =
      services_.categories->Get(core::CategoryId(category_id));
  // Only a category of this operation's kind - never a group (ADR-0015).
  if (!category || category->is_group || category->kind != KindOf(type_)) {
    return;
  }
  category_ = std::move(*category);
  emit changed();
}

// A new date can have another market rate.
void OperationEditor::setToday() {
  date_ = today_();
  UpdateLinkedFields();
  emit changed();
}

void OperationEditor::setYesterday() {
  date_ = std::chrono::year_month_day{std::chrono::sys_days{today_()} -
                                      std::chrono::days{1}};
  UpdateLinkedFields();
  emit changed();
}

void OperationEditor::setDate(int year, int month, int day) {
  const std::chrono::year_month_day date{
      std::chrono::year{year}, std::chrono::month{static_cast<unsigned>(month)},
      std::chrono::day{static_cast<unsigned>(day)}};
  if (date.ok()) {
    date_ = date;
    UpdateLinkedFields();
    emit changed();
  }
}

void OperationEditor::flipRate() {
  if (linked_.has_value()) {
    linked_->Flip();
    emit changed();
  }
}

bool OperationEditor::load(qint64 operation_id) {
  startNew();
  // The linked fields of the pre-filled accounts do not belong to it.
  linked_.reset();
  linked_currencies_.reset();
  const core::Result<core::Operation> operation =
      services_.operations->Get(core::OperationId(operation_id));
  if (!operation) {
    error_text_ = QString::fromStdString(operation.error().message);
    emit changed();
    return false;
  }
  const core::OperationDraft& draft = operation->draft;
  const core::Movement& first = draft.movements().front();
  // An archived account is shown as it is; the core refuses to change its
  // operations (ADR-0019) and says so on save.
  std::optional<ChosenAccount> account = LoadAccount(first.account_id);
  if (!account.has_value()) {
    error_text_ = tr("The account of this operation cannot be read.");
    emit changed();
    return false;
  }
  type_ = draft.type();
  date_ = draft.date();
  comment_ = QString::fromStdString(draft.comment());
  // The amounts as the user types them: positive, "." as decimal separator.
  const core::Money out =
      first.amount.IsNegative() ? -first.amount : first.amount;
  amount_text_ = QString::fromStdString(
      core::FormatAmount(out.minor_units(), account->minor_digits));
  account_ = std::move(account);
  if (type_ == core::OperationType::kTransfer) {
    const core::Movement& in = draft.movements().back();
    to_account_ = LoadAccount(in.account_id);
    // Between currencies both amounts are kept, the rate is calculated.
    UpdateLinkedFields();
    if (linked_.has_value()) {
      linked_->Load(out.minor_units(), in.amount.minor_units());
    }
  } else if (first.category_id.has_value()) {
    if (core::Result<core::Category> category =
            services_.categories->Get(*first.category_id)) {
      category_ = std::move(*category);
    }
  }
  operation_id_ = operation->id;
  accounts_chosen_ = true;
  LoadRecentCategories();
  emit changed();
  return true;
}

bool OperationEditor::save(bool confirmed) {
  warning_text_.clear();
  const core::Result<core::OperationDraft> draft = BuildDraft();
  if (draft && !confirmed &&
      !AcceptWarnings(
          services_.balance_service->CheckDraft(*draft, operation_id_))) {
    return false;
  }
  core::Result<core::Operation> stored =
      draft.and_then([&](const core::OperationDraft& valid) {
        return operation_id_.has_value()
                   ? services_.operation_service->Update(*operation_id_, valid)
                   : services_.operation_service->Post(valid);
      });
  if (!stored) {
    error_text_ = QString::fromStdString(stored.error().message);
    saved_text_.clear();
    emit changed();
    return false;
  }
  saved_text_ = tr("%1 %2 saved").arg(TypeTitle(type_), AmountText(*stored));
  error_text_.clear();
  emit changed();
  emit saved();
  return true;
}

bool OperationEditor::deleteOperation(bool confirmed) {
  warning_text_.clear();
  if (!operation_id_.has_value()) {
    return false;
  }
  const core::OperationId id = *operation_id_;
  if (!confirmed &&
      !AcceptWarnings(services_.balance_service->CheckDelete(id))) {
    return false;
  }
  // The message describes the operation as it is stored, not the form.
  const core::Result<core::Operation> stored = services_.operations->Get(id);
  const core::Status status =
      stored ? services_.operation_service->Delete(id)
             : core::Status(std::unexpected(stored.error()));
  if (!status) {
    error_text_ = QString::fromStdString(status.error().message);
    emit changed();
    return false;
  }
  saved_text_ = tr("%1 %2 deleted")
                    .arg(TypeTitle(stored->draft.type()), AmountText(*stored));
  operation_id_.reset();
  error_text_.clear();
  emit changed();
  emit saved();
  return true;
}

// --- Helpers
// ------------------------------------------------------------------

bool OperationEditor::AcceptWarnings(
    const core::Result<std::vector<core::BalanceWarning>>& warnings) {
  if (!warnings) {
    error_text_ = QString::fromStdString(warnings.error().message);
  } else if (!warnings->empty()) {
    warning_text_ = WarningText(*warnings);
    error_text_.clear();
  } else {
    return true;
  }
  saved_text_.clear();
  emit changed();
  return false;
}

QString OperationEditor::WarningText(
    const std::vector<core::BalanceWarning>& warnings) const {
  QStringList lines;
  for (const core::BalanceWarning& warning : warnings) {
    const core::Result<core::Currency> currency =
        services_.currencies->Get(warning.lowest.currency());
    const QString lowest =
        currency ? FormatMoney(warning.lowest, currency->minor_digits())
                 : QString::fromUtf8(warning.lowest.currency().code());
    lines.append(tr("%1 goes below zero: %2 on %3.")
                     .arg(QString::fromStdString(warning.account.name), lowest,
                          QLocale().toString(ToQDate(warning.date),
                                             QLocale::ShortFormat)));
  }
  return lines.join(u'\n');
}

void OperationEditor::UpdateLinkedFields() {
  // The accounts are checked here too, so the optionals below are known to
  // hold values (needsAmountIn() checks them as well).
  if (!account_.has_value() || !to_account_.has_value() || !needsAmountIn()) {
    if (linked_.has_value()) {
      // The amount the user sees stays, typed or calculated.
      amount_text_ = QString::fromStdString(linked_->Text(kAmountOut));
      linked_.reset();
      linked_currencies_.reset();
    }
    return;
  }
  const std::pair currencies{account_->account.currency,
                             to_account_->account.currency};
  if (!linked_.has_value() || linked_currencies_ != currencies) {
    // Other currencies: start again, keeping an amount the user typed.
    const bool keep_amount =
        !linked_.has_value() || !linked_->IsCalculated(kAmountOut);
    const std::string amount = amountText().toStdString();
    core::TransferAmounts& fresh =
        linked_.emplace(account_->minor_digits, to_account_->minor_digits);
    linked_currencies_ = currencies;
    if (keep_amount && !amount.empty()) {
      fresh.Edit(kAmountOut, amount);
    }
  }
  // Without a chain of rates the rate field starts empty.
  const core::Result<core::RateRatio> market =
      services_.conversion_service->MarketRate(currencies.first,
                                               currencies.second, date_);
  if (linked_.has_value()) {
    linked_->SetMarketRate(market ? std::optional(*market) : std::nullopt);
  }
}

QString OperationEditor::AmountText(const core::Operation& operation) const {
  // The first movement is on the (source) account: negative for an expense
  // and for the source of a transfer.
  const core::Movement& first = operation.draft.movements().front();
  const std::optional<ChosenAccount> account = LoadAccount(first.account_id);
  const core::Money amount =
      first.amount.IsNegative() ? -first.amount : first.amount;
  return account.has_value() ? FormatMoney(amount, account->minor_digits)
                             : QString::fromUtf8(amount.currency().code());
}

std::optional<OperationEditor::ChosenAccount> OperationEditor::LoadAccount(
    core::AccountId id) const {
  core::Result<core::Account> account = services_.accounts->Get(id);
  if (!account) {
    return std::nullopt;
  }
  const core::Result<core::Currency> currency =
      services_.currencies->Get(account->currency);
  if (!currency) {
    return std::nullopt;
  }
  return ChosenAccount{.account = std::move(*account),
                       .minor_digits = currency->minor_digits()};
}

std::optional<OperationEditor::ChosenAccount>
OperationEditor::FirstActiveAccount(
    std::optional<core::AccountId> except) const {
  const core::Result<std::vector<core::Account>> accounts =
      services_.accounts->List();
  if (!accounts) {
    return std::nullopt;
  }
  for (const core::Account& account : *accounts) {
    if (!account.archived && account.id != except) {
      return LoadAccount(account.id);
    }
  }
  return std::nullopt;
}

void OperationEditor::ApplyDefaultAccounts() {
  const auto active = [](std::optional<ChosenAccount> account) {
    return account.has_value() && !account->account.archived
               ? std::move(account)
               : std::nullopt;
  };
  account_.reset();
  to_account_.reset();
  if (const core::Result<core::Operation> latest =
          services_.operations->Latest(type_)) {
    const std::vector<core::Movement>& movements = latest->draft.movements();
    // Expense and income: one movement; transfer: first out, then in.
    account_ = active(LoadAccount(movements.front().account_id));
    if (type_ == core::OperationType::kTransfer) {
      to_account_ = active(LoadAccount(movements.back().account_id));
    }
  }
  if (!account_.has_value()) {
    account_ = FirstActiveAccount(std::nullopt);
  }
  if (type_ == core::OperationType::kTransfer) {
    FillToAccount();
  }
}

void OperationEditor::FillToAccount() {
  const std::optional<core::AccountId> from =
      account_.has_value() ? std::optional(account_->account.id) : std::nullopt;
  if (!to_account_.has_value() || to_account_->account.id == from) {
    to_account_ = FirstActiveAccount(from);
  }
}

void OperationEditor::LoadRecentCategories() {
  recent_categories_.clear();
  const core::Result<std::vector<core::CategoryId>> ids =
      services_.operations->RecentCategories(type_, kRecentCategoryCount);
  if (!ids) {
    return;  // only a convenience: the picker still offers every category
  }
  for (const core::CategoryId id : *ids) {
    if (const core::Result<core::Category> category =
            services_.categories->Get(id)) {
      recent_categories_.append(QVariantMap{
          {QStringLiteral("categoryId"),
           QVariant::fromValue(static_cast<qint64>(id.value()))},
          {QStringLiteral("name"), QString::fromStdString(category->name)}});
    }
  }
}

core::Result<core::OperationDraft> OperationEditor::BuildDraft() const {
  if (!account_.has_value()) {
    return Incomplete("choose an account");
  }
  const std::optional<std::int64_t> minor_units =
      linked_.has_value()
          ? linked_->amount_out()
          : ParsePositiveAmount(amount_text_, account_->minor_digits);
  if (!minor_units.has_value()) {
    return Incomplete("enter a positive amount");
  }
  const core::Money amount(*minor_units, account_->account.currency);
  std::string comment = comment_.trimmed().toStdString();

  if (type_ != core::OperationType::kTransfer) {
    if (!category_.has_value()) {
      return Incomplete("choose a category");
    }
    return type_ == core::OperationType::kExpense
               ? core::OperationDraft::Expense(date_, account_->account.id,
                                               category_->id, amount,
                                               std::move(comment))
               : core::OperationDraft::Income(date_, account_->account.id,
                                              category_->id, amount,
                                              std::move(comment));
  }

  if (!to_account_.has_value()) {
    return Incomplete("choose the target account");
  }
  // Same currency: the target receives the same amount (ADR-0006).
  const std::optional<std::int64_t> minor_units_in =
      linked_.has_value() ? linked_->amount_in() : minor_units;
  if (!minor_units_in.has_value()) {
    return Incomplete("enter the amount received");
  }
  return core::OperationDraft::Transfer(
      date_, account_->account.id, amount, to_account_->account.id,
      core::Money(*minor_units_in, to_account_->account.currency),
      std::move(comment));
}

}  // namespace mymoney::ui
