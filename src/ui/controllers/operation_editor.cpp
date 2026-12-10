#include "ui/controllers/operation_editor.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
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
#include <QUtf8StringView>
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
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/rate_ratio.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/services/balance_service.h"
#include "core/services/conversion_service.h"
#include "core/services/debt_service.h"
#include "core/services/label_service.h"
#include "core/services/operation_service.h"
#include "core/services/refund_service.h"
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
  if (text == u"refund") {
    return core::OperationType::kRefund;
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

// A label for QML (ADR-0024): {labelId, name}; labelId -1 if it has none
// yet.
QVariantMap LabelMap(std::optional<core::LabelId> id, const QString& name) {
  const qint64 label_id = id.has_value() ? id->value() : -1;
  return {
      {QStringLiteral("labelId"), QVariant::fromValue(label_id)},
      {QStringLiteral("name"), name},
  };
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
          services_.conversion_service != nullptr &&
          services_.refund_service != nullptr && services_.persons != nullptr &&
          services_.debt_service != nullptr && services_.labels != nullptr &&
          services_.label_service != nullptr && today_ != nullptr,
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
  // An edited operation keeps its type (ADR-0019), a linked refund too.
  if (!new_type.has_value() || *new_type == type_ || isEditing() ||
      isLinkedRefund()) {
    return;
  }
  type_ = *new_type;
  category_.reset();  // a category belongs to one kind
  if (type_ != core::OperationType::kExpense) {
    shares_.clear();  // only an expense is shared (ADR-0023)
  }
  // A person's account appears only in transfers (ADR-0023).
  const bool person_pays = type_ != core::OperationType::kTransfer &&
                           account_.has_value() && account_->account.is_debt();
  if (accounts_chosen_ && !person_pays) {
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
  emit sharesChanged();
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
  return account_.has_value() ? account_->label : QString();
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
  return to_account_.has_value() ? to_account_->label : QString();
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

QString OperationEditor::refundOfText() const {
  if (!refund_of_.has_value()) {
    return {};
  }
  const core::OperationDraft& draft = refund_of_->draft;
  return tr("Refund of %1, %2, %3")
      .arg(ExpenseLabel(*refund_of_),
           QLocale().toString(ToQDate(draft.date()),
                              QStringLiteral("d MMM yyyy")),
           MoneyText(-draft.movements().front().amount));
}

QString OperationEditor::requiredCurrencyCode() const {
  return refund_of_.has_value()
             ? QString::fromUtf8(refund_of_->draft.movements()
                                     .front()
                                     .amount.currency()
                                     .code())
             : QString();
}

bool OperationEditor::canRefund() const {
  // A joint expense is not refunded with a link (ADR-0023).
  return isEditing() && type_ == core::OperationType::kExpense &&
         account_.has_value() && !account_->account.archived && shares_.empty();
}

bool OperationEditor::canShare() const {
  return type_ == core::OperationType::kExpense;
}

QVariantList OperationEditor::shares() const {
  QVariantList list;
  for (const ShareRow& share : shares_) {
    list.append(QVariantMap{
        {
            QStringLiteral("personId"),
            QVariant::fromValue(static_cast<qint64>(share.person.id.value())),
        },
        {QStringLiteral("name"), QString::fromStdString(share.person.name)},
        {QStringLiteral("amountText"), share.amount_text},
    });
  }
  return list;
}

QVariantList OperationEditor::peopleToShare() const {
  QVariantList list;
  const core::Result<std::vector<core::Person>> persons =
      services_.persons->List();
  if (!persons) {
    return list;
  }
  for (const core::Person& person : *persons) {
    if (person.archived ||
        std::ranges::any_of(shares_, [&](const ShareRow& share) {
          return share.person.id == person.id;
        })) {
      continue;
    }
    list.append(QVariantMap{
        {
            QStringLiteral("personId"),
            QVariant::fromValue(static_cast<qint64>(person.id.value())),
        },
        {QStringLiteral("name"), QString::fromStdString(person.name)},
    });
  }
  return list;
}

QString OperationEditor::yourShareText() const {
  const std::optional<std::int64_t> amount = AmountMinorUnits();
  const std::optional<std::int64_t> shared = SharesMinorUnits();
  if (shares_.empty() || !account_.has_value() || !amount.has_value() ||
      !shared.has_value()) {
    return {};
  }
  return FormatMinorUnits(*amount - *shared, account_->minor_digits);
}

bool OperationEditor::sharesTooLarge() const {
  const std::optional<std::int64_t> amount = AmountMinorUnits();
  const std::optional<std::int64_t> shared = SharesMinorUnits();
  return amount.has_value() && shared.has_value() && *shared > *amount;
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

QVariantList OperationEditor::labels() const {
  QVariantList labels;
  for (const LabelChip& chip : labels_) {
    QVariantMap label = LabelMap(chip.id, chip.name);
    label.insert(QStringLiteral("archived"), chip.archived);
    labels.append(label);
  }
  return labels;
}

void OperationEditor::setLabelText(const QString& text) {
  if (text != label_text_) {
    label_text_ = text;
    emit labelTextChanged();
  }
}

QVariantList OperationEditor::labelSuggestions() const {
  const QString text = label_text_.trimmed();
  if (text.isEmpty()) {
    return {};
  }
  QVariantList suggestions;
  bool name_taken = false;  // by a label or a new chip
  for (const core::Label& label : label_catalogue_) {
    const QString name = QString::fromStdString(label.name);
    name_taken = name_taken || name == text;
    // Case ignored for every alphabet (QString knows Unicode); SQL LIKE
    // would only fold ASCII letters (ADR-0024).
    if (!label.archived && !HasLabel(label.id) &&
        suggestions.size() < kLabelSuggestionCount &&
        name.contains(text, Qt::CaseInsensitive)) {
      suggestions.append(LabelMap(label.id, name));
    }
  }
  name_taken =
      name_taken || std::ranges::any_of(labels_, [&](const LabelChip& chip) {
        return chip.name == text;
      });
  if (!name_taken) {
    suggestions.append(LabelMap(std::nullopt, text));
  }
  return suggestions;
}

QString OperationEditor::labelNote() const {
  const std::string text = label_text_.trimmed().toStdString();
  const auto label =
      std::ranges::find(label_catalogue_, text, &core::Label::name);
  if (label == label_catalogue_.end() || !label->archived ||
      HasLabel(label->id)) {
    return {};
  }
  return tr("'%1' is archived. Unarchive it on the Labels page to add it.")
      .arg(QString::fromStdString(label->name));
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
    // Every share can be read and they fit into the amount (ADR-0023).
    return category_.has_value() &&
           (shares_.empty() ||
            (SharesMinorUnits().has_value() && !sharesTooLarge()));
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
  shares_.clear();
  date_ = today_();
  comment_.clear();
  labels_.clear();
  label_text_.clear();
  error_text_.clear();
  warning_text_.clear();
  saved_text_.clear();
  accounts_chosen_ = false;
  operation_id_.reset();
  refund_of_.reset();
  ApplyDefaultAccounts();
  UpdateLinkedFields();
  LoadRecentCategories();
  LoadLabelCatalogue();
  emit changed();
  emit sharesChanged();
  LabelsUpdated();
}

void OperationEditor::chooseAccount(qint64 account_id) {
  std::optional<ChosenAccount> account =
      LoadAccount(core::AccountId(account_id));
  if (!account.has_value() || account->account.archived) {
    return;
  }
  // A linked refund goes to an account in the expense's currency (ADR-0022).
  if (isLinkedRefund() && QString::fromUtf8(account->account.currency.code()) !=
                              requiredCurrencyCode()) {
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
  // A linked refund has the category of its expense (ADR-0022).
  if (!category || category->is_group || category->kind != KindOf(type_) ||
      isLinkedRefund()) {
    return;
  }
  category_ = std::move(*category);
  emit changed();
}

void OperationEditor::choosePerson(qint64 person_id) {
  if (type_ != core::OperationType::kTransfer || !to_account_.has_value()) {
    return;
  }
  if (std::optional<ChosenAccount> account =
          PersonAccount(person_id, to_account_->account.currency)) {
    account_ = std::move(account);
    accounts_chosen_ = true;
    UpdateLinkedFields();
    emit changed();
  }
}

void OperationEditor::chooseToPerson(qint64 person_id) {
  if (type_ != core::OperationType::kTransfer || !account_.has_value()) {
    return;
  }
  if (std::optional<ChosenAccount> account =
          PersonAccount(person_id, account_->account.currency)) {
    to_account_ = std::move(account);
    accounts_chosen_ = true;
    UpdateLinkedFields();
    emit changed();
  }
}

void OperationEditor::addShare(qint64 person_id) {
  core::Result<core::Person> person =
      services_.persons->Get(core::PersonId(person_id));
  if (!canShare() || !person || person->archived ||
      std::ranges::any_of(shares_, [&](const ShareRow& share) {
        return share.person.id == person->id;
      })) {
    return;
  }
  shares_.push_back({.person = std::move(*person), .amount_text = {}});
  emit changed();
  emit sharesChanged();
}

void OperationEditor::removeShare(int index) {
  if (index >= 0 && std::cmp_less(index, shares_.size())) {
    shares_.erase(std::next(shares_.begin(), index));
    emit changed();
    emit sharesChanged();
  }
}

void OperationEditor::setShareAmount(int index, const QString& text) {
  if (index >= 0 && std::cmp_less(index, shares_.size())) {
    ShareRow& share = shares_.at(static_cast<std::size_t>(index));
    if (share.amount_text != text) {
      share.amount_text = text;
      emit changed();
    }
  }
}

void OperationEditor::splitEqually() {
  const std::optional<std::int64_t> amount = AmountMinorUnits();
  if (shares_.empty() || !account_.has_value() || !amount.has_value()) {
    return;
  }
  const core::Money each =
      core::EqualShare(core::Money(*amount, account_->account.currency),
                       static_cast<int>(shares_.size()));
  const QString text = QString::fromStdString(
      core::FormatAmount(each.minor_units(), account_->minor_digits));
  for (ShareRow& share : shares_) {
    share.amount_text = text;
  }
  emit changed();
  emit sharesChanged();
}

void OperationEditor::addLabel(qint64 label_id) {
  const core::Label* label = FindLabel(core::LabelId(label_id));
  if (label == nullptr || label->archived || HasLabel(label->id)) {
    return;
  }
  labels_.push_back({
      .id = label->id,
      .name = QString::fromStdString(label->name),
      .archived = false,
  });
  label_text_.clear();
  LabelsUpdated();
}

void OperationEditor::acceptLabelText() {
  const QString text = label_text_.trimmed();
  if (text.isEmpty()) {
    return;
  }
  const auto label = std::ranges::find(label_catalogue_, text.toStdString(),
                                       &core::Label::name);
  if (label != label_catalogue_.end()) {
    if (label->archived) {
      return;  // labelNote says why
    }
    if (!HasLabel(label->id)) {
      labels_.push_back({.id = label->id, .name = text, .archived = false});
    }
  } else if (std::ranges::none_of(labels_, [&](const LabelChip& chip) {
               return chip.name == text;
             })) {
    labels_.push_back({.id = std::nullopt, .name = text, .archived = false});
  }
  label_text_.clear();
  LabelsUpdated();
}

void OperationEditor::removeLabel(int index) {
  if (index < 0 || std::cmp_greater_equal(index, labels_.size())) {
    return;
  }
  labels_.erase(std::next(labels_.begin(), index));
  LabelsUpdated();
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
  const int minor_digits = account->minor_digits;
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
    LoadShares(draft, minor_digits);
  }
  if (const std::optional<core::OperationId> expense_id = draft.refund_of();
      expense_id.has_value()) {
    if (core::Result<core::Operation> expense =
            services_.operations->Get(*expense_id)) {
      refund_of_ = std::move(*expense);
    }
  }
  operation_id_ = operation->id;
  accounts_chosen_ = true;
  labels_ = LabelChips(draft.labels());
  LoadRecentCategories();
  emit changed();
  emit sharesChanged();
  LabelsUpdated();
  return true;
}

bool OperationEditor::startRefund() {
  if (!canRefund() || !operation_id_.has_value()) {
    return false;
  }
  // The expense as stored, not as the form may show it now.
  const core::Result<core::Operation> expense =
      services_.operations->Get(*operation_id_);
  std::optional<ChosenAccount> account;
  std::optional<core::Category> category;
  std::int64_t not_refunded = 0;
  if (expense) {
    const core::Movement& spent = expense->draft.movements().front();
    account = LoadAccount(spent.account_id);
    const std::optional<core::CategoryId> category_id = spent.category_id;
    if (category_id.has_value()) {
      if (core::Result<core::Category> loaded =
              services_.categories->Get(*category_id)) {
        category = std::move(*loaded);
      }
    }
    const core::Result<std::vector<core::RefundedTotal>> refunded =
        services_.operations->SumRefunds({expense->id});
    not_refunded =
        -spent.amount.minor_units() -
        (refunded && !refunded->empty() ? refunded->front().minor_units : 0);
  }
  if (!account.has_value() || account->account.archived ||
      !category.has_value()) {
    error_text_ = tr("This expense cannot be refunded here.");
    emit changed();
    return false;
  }

  startNew();
  type_ = core::OperationType::kRefund;
  amount_text_ = not_refunded > 0 ? QString::fromStdString(core::FormatAmount(
                                        not_refunded, account->minor_digits))
                                  : QString();
  account_ = std::move(account);
  category_ = std::move(category);
  refund_of_ = *expense;
  accounts_chosen_ = true;
  // Archived ones too: the expense has them (ADR-0024 amendment).
  labels_ = LabelChips(expense->draft.labels());
  UpdateLinkedFields();
  LoadRecentCategories();
  emit changed();
  LabelsUpdated();
  return true;
}

bool OperationEditor::save(bool confirmed) {
  warning_text_.clear();
  const core::Result<core::OperationDraft> draft = BuildDraft();
  if (draft && !confirmed && !AcceptWarnings(SaveWarnings(*draft))) {
    return false;
  }
  core::Result<core::Operation> stored =
      draft.and_then([&](core::OperationDraft valid) {
        // New labels right before the operation (ADR-0024); if it then
        // fails, they stay unused.
        return CreateNewLabels().and_then(
            [&](std::vector<core::LabelId> label_ids) {
              valid.SetLabels(std::move(label_ids));
              return operation_id_.has_value()
                         ? services_.operation_service->Update(*operation_id_,
                                                               valid)
                         : services_.operation_service->Post(valid);
            });
      });
  emit labelsChanged();  // new labels have ids now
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
      !AcceptWarnings(services_.balance_service->CheckDelete(id).transform(
          [&](const std::vector<core::BalanceWarning>& warnings) {
            return BalanceWarningLines(warnings);
          }))) {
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

bool OperationEditor::AcceptWarnings(const core::Result<QStringList>& lines) {
  if (!lines) {
    error_text_ = QString::fromStdString(lines.error().message);
  } else if (!lines->isEmpty()) {
    warning_text_ = lines->join(u'\n');
    error_text_.clear();
  } else {
    return true;
  }
  saved_text_.clear();
  emit changed();
  return false;
}

core::Result<QStringList> OperationEditor::SaveWarnings(
    const core::OperationDraft& draft) const {
  const core::Result<std::vector<core::BalanceWarning>> balance =
      services_.balance_service->CheckDraft(draft, operation_id_);
  if (!balance) {
    return std::unexpected(balance.error());
  }
  const core::Result<std::optional<core::RefundWarning>> refund =
      services_.refund_service->CheckDraft(draft, operation_id_);
  if (!refund) {
    return std::unexpected(refund.error());
  }
  QStringList lines = BalanceWarningLines(*balance);
  if (const std::optional<core::RefundWarning>& warning = *refund;
      warning.has_value()) {
    lines.append(RefundWarningLine(*warning));
  }
  return lines;
}

QStringList OperationEditor::BalanceWarningLines(
    const std::vector<core::BalanceWarning>& warnings) const {
  QStringList lines;
  for (const core::BalanceWarning& warning : warnings) {
    lines.append(tr("%1 goes below zero: %2 on %3.")
                     .arg(QString::fromStdString(warning.account.name),
                          MoneyText(warning.lowest),
                          QLocale().toString(ToQDate(warning.date),
                                             QLocale::ShortFormat)));
  }
  return lines;
}

QString OperationEditor::RefundWarningLine(
    const core::RefundWarning& warning) const {
  return tr("Refunds of %1 would be %2, more than the expense (%3).")
      .arg(ExpenseLabel(warning.expense), MoneyText(warning.refunded),
           MoneyText(-warning.expense.draft.movements().front().amount));
}

QString OperationEditor::ExpenseLabel(const core::Operation& expense) const {
  const core::OperationDraft& draft = expense.draft;
  if (!draft.comment().empty()) {
    return QStringLiteral("'%1'").arg(QString::fromStdString(draft.comment()));
  }
  const std::optional<core::CategoryId> category_id =
      draft.movements().front().category_id;
  if (category_id.has_value()) {
    if (const core::Result<core::Category> category =
            services_.categories->Get(*category_id)) {
      return QStringLiteral("'%1'").arg(QString::fromStdString(category->name));
    }
  }
  return tr("the expense");
}

QString OperationEditor::MoneyText(const core::Money& money) const {
  const core::Result<core::Currency> currency =
      services_.currencies->Get(money.currency());
  return currency ? FormatMoney(money, currency->minor_digits())
                  : QString::fromUtf8(money.currency().code());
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
  QString label = QString::fromStdString(account->name);
  if (account->person_id.has_value()) {
    const core::Result<core::Person> person =
        services_.persons->Get(*account->person_id);
    label = QStringLiteral("%1 · %2").arg(
        person ? QString::fromStdString(person->name) : QString(),
        QUtf8StringView(account->currency.code()).toString());
  }
  return ChosenAccount{
      .account = std::move(*account),
      .minor_digits = currency->minor_digits(),
      .label = std::move(label),
  };
}

std::optional<OperationEditor::ChosenAccount> OperationEditor::PersonAccount(
    qint64 person_id, core::CurrencyCode currency) const {
  const core::Result<core::Account> account =
      services_.debt_service->DebtAccount(core::PersonId(person_id), currency);
  return account ? LoadAccount(account->id) : std::nullopt;
}

void OperationEditor::LoadShares(const core::OperationDraft& draft,
                                 int minor_digits) {
  shares_.clear();
  for (const core::Share& share : draft.shares()) {
    const core::Result<core::Person> person =
        services_.accounts->Get(share.account_id)
            .and_then([&](const core::Account& account)
                          -> core::Result<core::Person> {
              if (!account.person_id.has_value()) {
                return core::MakeError(core::ErrorCode::kNotFound,
                                       "a share is not a person's");
              }
              return services_.persons->Get(*account.person_id);
            });
    if (person) {
      shares_.push_back({
          .person = *person,
          .amount_text = QString::fromStdString(
              core::FormatAmount(share.amount.minor_units(), minor_digits)),
      });
    }
  }
}

std::optional<std::int64_t> OperationEditor::AmountMinorUnits() const {
  if (!account_.has_value()) {
    return std::nullopt;
  }
  return linked_.has_value()
             ? linked_->amount_out()
             : ParsePositiveAmount(amount_text_, account_->minor_digits);
}

std::optional<std::int64_t> OperationEditor::SharesMinorUnits() const {
  if (!account_.has_value()) {
    return std::nullopt;
  }
  std::int64_t total = 0;
  for (const ShareRow& share : shares_) {
    const std::optional<std::int64_t> amount =
        ParsePositiveAmount(share.amount_text, account_->minor_digits);
    if (!amount.has_value()) {
      return std::nullopt;
    }
    total += *amount;
  }
  return total;
}

core::Result<std::vector<core::Share>> OperationEditor::BuildShares(
    const ChosenAccount& payer) const {
  std::vector<core::Share> shares;
  for (const ShareRow& share : shares_) {
    const std::optional<std::int64_t> amount =
        ParsePositiveAmount(share.amount_text, payer.minor_digits);
    if (!amount.has_value()) {
      return Incomplete("enter a positive amount for every share");
    }
    const core::Result<core::Account> account =
        services_.debt_service->DebtAccount(share.person.id,
                                            payer.account.currency);
    if (!account) {
      return std::unexpected(account.error());
    }
    shares.push_back({
        .account_id = account->id,
        .amount = core::Money(*amount, payer.account.currency),
    });
  }
  return shares;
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
  // A refund offers the categories of recent expenses.
  const core::Result<std::vector<core::CategoryId>> ids =
      services_.operations->RecentCategories(
          type_ == core::OperationType::kRefund ? core::OperationType::kExpense
                                                : type_,
          kRecentCategoryCount);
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

void OperationEditor::LoadLabelCatalogue() {
  core::Result<std::vector<core::Label>> labels = services_.labels->List();
  // Without it the form offers no labels; the operation's own are still
  // read one by one (LabelChips).
  label_catalogue_ = labels ? std::move(*labels) : std::vector<core::Label>{};
}

const core::Label* OperationEditor::FindLabel(core::LabelId id) const {
  const auto label = std::ranges::find(label_catalogue_, id, &core::Label::id);
  return label != label_catalogue_.end() ? &*label : nullptr;
}

bool OperationEditor::HasLabel(core::LabelId id) const {
  return std::ranges::any_of(
      labels_, [&](const LabelChip& chip) { return chip.id == id; });
}

std::vector<OperationEditor::LabelChip> OperationEditor::LabelChips(
    const std::vector<core::LabelId>& ids) const {
  std::vector<LabelChip> chips;
  for (const core::LabelId id : ids) {
    if (const core::Label* label = FindLabel(id)) {
      chips.push_back({
          .id = id,
          .name = QString::fromStdString(label->name),
          .archived = label->archived,
      });
    } else {
      // Kept even if it cannot be read: saving must not drop it.
      const core::Result<core::Label> stored = services_.labels->Get(id);
      chips.push_back({
          .id = id,
          .name = stored ? QString::fromStdString(stored->name)
                         : QStringLiteral("#%1").arg(id.value()),
          .archived = stored && stored->archived,
      });
    }
  }
  // As the journal lists them.
  std::ranges::sort(chips, [](const LabelChip& a, const LabelChip& b) {
    return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
  });
  return chips;
}

void OperationEditor::LabelsUpdated() {
  recent_labels_.clear();
  // The ones the operation has are skipped, so ask for that many more.
  const core::Result<std::vector<core::LabelId>> ids =
      services_.operations->RecentLabels(kRecentLabelCount +
                                         static_cast<int>(labels_.size()));
  if (ids) {  // only a convenience: the field still finds every label
    for (const core::LabelId id : *ids) {
      const core::Label* label = FindLabel(id);
      if (label != nullptr && !HasLabel(id) &&
          recent_labels_.size() < kRecentLabelCount) {
        recent_labels_.append(
            LabelMap(id, QString::fromStdString(label->name)));
      }
    }
  }
  emit labelsChanged();
  emit labelTextChanged();
}

core::Result<std::vector<core::LabelId>> OperationEditor::CreateNewLabels() {
  std::vector<core::LabelId> ids;
  ids.reserve(labels_.size());
  for (LabelChip& chip : labels_) {
    if (!chip.id.has_value()) {
      core::Result<core::Label> created =
          services_.label_service->Create(chip.name.toStdString());
      if (!created) {
        return std::unexpected(created.error());
      }
      // A second save() after a failed one does not create it again.
      chip.id = created->id;
      label_catalogue_.push_back(std::move(*created));
    }
    ids.push_back(*chip.id);
  }
  return ids;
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
    switch (type_) {
      case core::OperationType::kExpense:
        return BuildShares(*account_).and_then(
            [&](std::vector<core::Share> shares) {
              return core::OperationDraft::Expense(
                  date_, account_->account.id, category_->id, amount,
                  std::move(comment), std::move(shares));
            });
      case core::OperationType::kIncome:
        return core::OperationDraft::Income(date_, account_->account.id,
                                            category_->id, amount,
                                            std::move(comment));
      case core::OperationType::kRefund:
        return core::OperationDraft::Refund(
            date_, account_->account.id, category_->id, amount,
            std::move(comment),
            refund_of_.has_value() ? std::optional(refund_of_->id)
                                   : std::nullopt);
      case core::OperationType::kTransfer:
        break;
    }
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
