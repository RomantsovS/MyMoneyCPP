#include "ui/models/journal_model.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QJSEngine>
#include <QLocale>
#include <QModelIndex>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QtGlobal>

#include "core/account.h"
#include "core/category.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/strong_id.h"
#include "ui/date_convert.h"
#include "ui/money_format.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {
namespace {

using AccountInfo = JournalModel::AccountInfo;
using AccountNames = std::map<core::AccountId, AccountInfo>;
using CategoryNames = std::map<core::CategoryId, QString>;
using LabelNames = std::map<core::LabelId, QString>;

QVariantMap Choice(qint64 id, const QString& name) {
  return {{QStringLiteral("id"), QVariant::fromValue(id)},
          {QStringLiteral("name"), name}};
}

QString KindText(core::OperationType type) {
  switch (type) {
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

// "Октябрь 2026": the standalone month name, capitalized (Russian names are
// lower case).
QString MonthTitle(std::chrono::year_month month) {
  QString name = QLocale().standaloneMonthName(
      static_cast<int>(static_cast<unsigned>(month.month())));
  if (!name.isEmpty()) {
    name.front() = name.front().toUpper();
  }
  return QStringLiteral("%1 %2").arg(name).arg(static_cast<int>(month.year()));
}

// Adds `all` with their names and their currencies' decimal places; a
// person's account is named "Anna · EUR".
core::Status AddAccounts(const std::vector<core::Account>& all,
                         const std::vector<core::Person>& persons,
                         core::CurrencyRepository& currencies,
                         AccountNames& names) {
  for (const core::Account& account : all) {
    const core::Result<core::Currency> currency =
        currencies.Get(account.currency);
    if (!currency) {
      return std::unexpected(currency.error());
    }
    AccountInfo info{
        .name = QString::fromStdString(account.name),
        .minor_digits = currency->minor_digits(),
        .person = {},
    };
    if (account.person_id.has_value()) {
      const auto person =
          std::ranges::find(persons, *account.person_id, &core::Person::id);
      info.person = person != persons.end()
                        ? QString::fromStdString(person->name)
                        : QString();
      info.name = QStringLiteral("%1 · %2").arg(
          info.person, QString::fromUtf8(account.currency.code()));
    }
    names.emplace(account.id, std::move(info));
  }
  return {};
}

// Every account, your own and the people's, with its name and its currency's
// decimal places.
core::Result<AccountNames> LoadAccounts(
    core::AccountRepository& accounts, core::CurrencyRepository& currencies,
    const std::vector<core::Person>& persons) {
  AccountNames names;
  return accounts.List()
      .and_then([&](const std::vector<core::Account>& own) {
        return AddAccounts(own, persons, currencies, names);
      })
      .and_then([&] { return accounts.ListDebtAccounts(); })
      .and_then([&](const std::vector<core::Account>& debts) {
        return AddAccounts(debts, persons, currencies, names);
      })
      .transform([&] { return std::move(names); });
}

// "Any account", then your accounts - also archived ones - in id order.
QVariantList AccountChoices(const AccountNames& accounts) {
  QVariantList choices{Choice(-1, JournalModel::tr("Any account"))};
  for (const auto& [id, account] : accounts) {
    if (account.person.isEmpty()) {
      choices.append(Choice(id.value(), account.name));
    }
  }
  return choices;
}

// "Anyone", then every person - also archived ones.
QVariantList PersonChoices(const std::vector<core::Person>& persons) {
  QVariantList choices{Choice(-1, JournalModel::tr("Anyone"))};
  for (const core::Person& person : persons) {
    choices.append(
        Choice(person.id.value(), QString::fromStdString(person.name)));
  }
  return choices;
}

// "Any label", then every label - also archived ones; by name.
QVariantList LabelChoices(const std::vector<core::Label>& labels) {
  QVariantList choices{Choice(-1, JournalModel::tr("Any label"))};
  for (const core::Label& label : labels) {
    choices.append(
        Choice(label.id.value(), QString::fromStdString(label.name)));
  }
  return choices;
}

LabelNames NamesOf(const std::vector<core::Label>& labels) {
  LabelNames names;
  for (const core::Label& label : labels) {
    names.emplace(label.id, QString::fromStdString(label.name));
  }
  return names;
}

// The operation's labels by name (ADR-0024): "Rome, Vacation 2026.08".
QString LabelsText(const core::OperationDraft& draft, const LabelNames& names) {
  QStringList texts;
  for (const core::LabelId id : draft.labels()) {
    const auto name = names.find(id);
    texts.append(name != names.end() ? name->second
                                     : QStringLiteral("#%1").arg(id.value()));
  }
  texts.sort(Qt::CaseInsensitive);
  return texts.join(QStringLiteral(", "));
}

// A joint expense (ADR-0023): "your share 30.00 · Anna 30.00, Boris 30.00".
QString SharesNote(const core::OperationDraft& draft,
                   const AccountNames& accounts) {
  if (!draft.has_shares()) {
    return {};
  }
  const core::Movement& paid = draft.movements().front();
  const int digits = accounts.at(paid.account_id).minor_digits;
  std::int64_t yours = -paid.amount.minor_units();
  QStringList others;
  for (const core::Share& share : draft.shares()) {
    yours -= share.amount.minor_units();
    others.append(QStringLiteral("%1 %2").arg(
        accounts.at(share.account_id).person,
        FormatMinorUnits(share.amount.minor_units(), digits)));
  }
  return JournalModel::tr("your share %1 · %2")
      .arg(FormatMinorUnits(yours, digits), others.join(QStringLiteral(", ")));
}

CategoryNames NamesOf(const std::vector<core::Category>& categories) {
  CategoryNames names;
  for (const core::Category& category : categories) {
    names.emplace(category.id, QString::fromStdString(category.name));
  }
  return names;
}

// Like the Categories page, for one kind: root categories, then each group
// followed by its categories (indented).
void AppendCategoryChoices(const std::vector<core::Category>& all,
                           core::CategoryKind kind, QVariantList* choices) {
  const auto choice = [](const core::Category& category, bool indented) {
    const QString name = QString::fromStdString(category.name);
    return Choice(category.id.value(),
                  indented ? QStringLiteral("    ") + name : name);
  };
  for (const core::Category& category : all) {
    if (category.kind == kind && !category.is_group &&
        !category.parent_id.has_value()) {
      choices->append(choice(category, false));
    }
  }
  for (const core::Category& group : all) {
    if (group.kind != kind || !group.is_group) {
      continue;
    }
    choices->append(choice(group, false));
    for (const core::Category& category : all) {
      if (category.parent_id == group.id) {
        choices->append(choice(category, true));
      }
    }
  }
}

// "Any category", then the expense and the income tree.
QVariantList CategoryChoices(const std::vector<core::Category>& all) {
  QVariantList choices{Choice(-1, JournalModel::tr("Any category"))};
  AppendCategoryChoices(all, core::CategoryKind::kExpense, &choices);
  AppendCategoryChoices(all, core::CategoryKind::kIncome, &choices);
  return choices;
}

// The texts of a journal row that depend on the operation's type.
struct RowTexts {
  QString title;    // the category, or "From → To"
  QString account;  // empty for a transfer (it is in the title)
  QString amount;   // with its sign; "a → b" between currencies
};

RowTexts TextsOf(const core::OperationDraft& draft,
                 const AccountNames& accounts,
                 const CategoryNames& categories) {
  const core::Movement& first = draft.movements().front();
  const AccountInfo& from = accounts.at(first.account_id);
  if (draft.type() == core::OperationType::kTransfer) {
    const core::Movement& in = draft.movements().back();
    const AccountInfo& to = accounts.at(in.account_id);
    QString amount = FormatMoney(-first.amount, from.minor_digits);
    if (in.amount.currency() != first.amount.currency()) {
      amount += QStringLiteral(" → ") + FormatMoney(in.amount, to.minor_digits);
    }
    return {.title = QStringLiteral("%1 → %2").arg(from.name, to.name),
            .account = {},
            .amount = amount};
  }
  // An expense is stored negative, so it shows its minus sign.
  QString amount = FormatMoney(first.amount, from.minor_digits);
  if (first.amount.IsPositive()) {
    amount.prepend(QLocale().positiveSign());
  }
  const std::optional<core::CategoryId> category_id = first.category_id;
  QString title =
      category_id.has_value() ? categories.at(*category_id) : QString();
  if (draft.type() == core::OperationType::kRefund) {
    title = JournalModel::tr("Refund · %1").arg(title);
  }
  return {.title = std::move(title), .account = from.name, .amount = amount};
}

// The expenses among `operations`, for one SumRefunds query.
std::vector<core::OperationId> ExpenseIds(
    const std::vector<core::Operation>& operations) {
  std::vector<core::OperationId> ids;
  for (const core::Operation& operation : operations) {
    if (operation.draft.type() == core::OperationType::kExpense) {
      ids.push_back(operation.id);
    }
  }
  return ids;
}

std::map<core::OperationId, std::int64_t> TotalsById(
    const std::vector<core::RefundedTotal>& totals) {
  std::map<core::OperationId, std::int64_t> result;
  for (const core::RefundedTotal& total : totals) {
    result.emplace(total.expense_id, total.minor_units);
  }
  return result;
}

// The month of today's date - the first month the journal shows.
std::chrono::year_month CurrentMonth(const JournalModel::TodayFunction& today) {
  core::Check(today != nullptr, "JournalModel needs today");
  const std::chrono::year_month_day date = today();
  return date.year() / date.month();
}

}  // namespace

JournalModel::JournalModel(core::AccountRepository* accounts,
                           core::CategoryRepository* categories,
                           core::CurrencyRepository* currencies,
                           core::OperationRepository* operations,
                           core::PersonRepository* persons,
                           core::LabelRepository* labels, TodayFunction today,
                           QObject* parent)
    : QAbstractListModel(parent),
      accounts_(accounts),
      categories_(categories),
      currencies_(currencies),
      operations_(operations),
      persons_(persons),
      labels_(labels),
      today_(std::move(today)),
      month_(CurrentMonth(today_)) {
  core::Check(accounts_ != nullptr && categories_ != nullptr &&
                  currencies_ != nullptr && operations_ != nullptr &&
                  persons_ != nullptr && labels_ != nullptr,
              "JournalModel needs its repositories");
}

JournalModel* JournalModel::create(QQmlEngine* qml_engine,
                                   QJSEngine* /*js_engine*/) {
  return SingletonInstance<JournalModel>::ForEngine(qml_engine);
}

int JournalModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant JournalModel::data(const QModelIndex& index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row& row = rows_.at(static_cast<std::size_t>(index.row()));
  switch (role) {
    case kOperationIdRole:
      return QVariant::fromValue(static_cast<qint64>(row.id.value()));
    case kDayTextRole:
      return row.day_text;
    case Qt::DisplayRole:
    case kTitleRole:
      return row.title;
    case kAccountRole:
      return row.account;
    case kAmountTextRole:
      return row.amount_text;
    case kKindRole:
      return row.kind;
    case kCommentRole:
      return row.comment;
    case kRefundNoteRole:
      return row.refund_note;
    case kOverRefundedRole:
      return row.over_refunded;
    case kSharesNoteRole:
      return row.shares_note;
    case kLabelsRole:
      return row.labels;
    default:
      return {};
  }
}

QHash<int, QByteArray> JournalModel::roleNames() const {
  return {
      {kOperationIdRole, "operationId"},
      {kDayTextRole, "dayText"},
      {kTitleRole, "title"},
      {kAccountRole, "account"},
      {kAmountTextRole, "amountText"},
      {kKindRole, "kind"},
      {kCommentRole, "comment"},
      {kRefundNoteRole, "refundNote"},
      {kOverRefundedRole, "overRefunded"},
      {kSharesNoteRole, "sharesNote"},
      {kLabelsRole, "labels"},
  };
}

int JournalModel::year() const { return static_cast<int>(month_.year()); }

int JournalModel::month() const {
  return static_cast<int>(static_cast<unsigned>(month_.month()));
}

QString JournalModel::monthTitle() const { return MonthTitle(month_); }

void JournalModel::setAccountId(qint64 account_id) {
  if (account_id != account_id_) {
    account_id_ = account_id;
    reload();
  }
}

QString JournalModel::accountName() const {
  for (const QVariant& choice : account_choices_) {
    const QVariantMap map = choice.toMap();
    if (map.value(QStringLiteral("id")).toLongLong() == account_id_) {
      return map.value(QStringLiteral("name")).toString();
    }
  }
  return {};
}

void JournalModel::setPersonId(qint64 person_id) {
  if (person_id != person_id_) {
    person_id_ = person_id;
    reload();
  }
}

QString JournalModel::personName() const {
  for (const QVariant& choice : person_choices_) {
    const QVariantMap map = choice.toMap();
    if (map.value(QStringLiteral("id")).toLongLong() == person_id_) {
      return map.value(QStringLiteral("name")).toString();
    }
  }
  return {};
}

void JournalModel::setCategoryId(qint64 category_id) {
  if (category_id != category_id_) {
    category_id_ = category_id;
    reload();
  }
}

QString JournalModel::categoryName() const {
  for (const QVariant& choice : category_choices_) {
    const QVariantMap map = choice.toMap();
    if (map.value(QStringLiteral("id")).toLongLong() == category_id_) {
      return map.value(QStringLiteral("name")).toString().trimmed();
    }
  }
  return {};
}

void JournalModel::setLabelId(qint64 label_id) {
  if (label_id != label_id_) {
    label_id_ = label_id;
    reload();
  }
}

QString JournalModel::labelName() const {
  for (const QVariant& choice : label_choices_) {
    const QVariantMap map = choice.toMap();
    if (map.value(QStringLiteral("id")).toLongLong() == label_id_) {
      return map.value(QStringLiteral("name")).toString();
    }
  }
  return {};
}

void JournalModel::setCommentText(const QString& text) {
  if (text != comment_text_) {
    comment_text_ = text;
    reload();
  }
}

void JournalModel::previousMonth() {
  month_ -= std::chrono::months{1};
  reload();
}

void JournalModel::nextMonth() {
  month_ += std::chrono::months{1};
  reload();
}

void JournalModel::reload() {
  std::vector<Row> rows;
  QVariantList account_choices;
  QVariantList category_choices;
  QVariantList person_choices;
  QVariantList label_choices;
  LabelNames label_names;
  bool truncated = false;

  // The names behind the ids, then the operations.
  const core::Result<std::vector<core::Person>> persons =
      labels_->List().and_then([&](const std::vector<core::Label>& labels) {
        label_choices = LabelChoices(labels);
        label_names = NamesOf(labels);
        // A deleted label filters nothing any more.
        if (label_id_ >= 0 && !label_names.contains(core::LabelId(label_id_))) {
          label_id_ = -1;
        }
        return persons_->List();
      });
  const core::Status status =
      persons
          .and_then([&](const std::vector<core::Person>& all) {
            person_choices = PersonChoices(all);
            return LoadAccounts(*accounts_, *currencies_, all);
          })
          .and_then([&](const AccountNames& accounts) {
            account_choices = AccountChoices(accounts);
            return categories_->List().and_then(
                [&](const std::vector<core::Category>& all) {
                  category_choices = CategoryChoices(all);
                  return operations_->List(Filter()).and_then(
                      [&](std::vector<core::Operation> operations) {
                        // Only a search is limited; a month shows all.
                        if (searching() && operations.size() > kSearchLimit) {
                          operations.erase(
                              std::next(operations.begin(), kSearchLimit),
                              operations.end());
                          truncated = true;
                        }
                        return operations_->SumRefunds(ExpenseIds(operations))
                            .transform(
                                [&](const std::vector<core::RefundedTotal>&
                                        totals) {
                                  rows = MakeRows(operations, accounts,
                                                  NamesOf(all), label_names,
                                                  TotalsById(totals));
                                });
                      });
                });
          });

  beginResetModel();
  if (status) {
    rows_ = std::move(rows);
    error_text_.clear();
  } else {
    rows_.clear();
    error_text_ = QString::fromStdString(status.error().message);
  }
  endResetModel();
  truncated_ = truncated;
  account_choices_ = std::move(account_choices);
  category_choices_ = std::move(category_choices);
  person_choices_ = std::move(person_choices);
  label_choices_ = std::move(label_choices);
  emit loaded();
}

std::vector<JournalModel::Row> JournalModel::MakeRows(
    const std::vector<core::Operation>& operations,
    const std::map<core::AccountId, AccountInfo>& accounts,
    const std::map<core::CategoryId, QString>& categories,
    const std::map<core::LabelId, QString>& labels,
    const std::map<core::OperationId, std::int64_t>& refunded) const {
  std::vector<Row> rows;
  rows.reserve(operations.size());
  for (const core::Operation& operation : operations) {
    const core::OperationDraft& draft = operation.draft;
    RowTexts texts = TextsOf(draft, accounts, categories);
    Row row{
        .id = operation.id,
        .day_text = DayText(draft.date()),
        .title = std::move(texts.title),
        .account = std::move(texts.account),
        .amount_text = std::move(texts.amount),
        .kind = KindText(draft.type()),
        .comment = QString::fromStdString(draft.comment()),
        .refund_note = {},
        .over_refunded = false,
        .shares_note = SharesNote(draft, accounts),
        .labels = LabelsText(draft, labels),
    };
    if (const auto total = refunded.find(operation.id);
        total != refunded.end()) {
      const core::Movement& spent = draft.movements().front();
      const int digits = accounts.at(spent.account_id).minor_digits;
      const std::int64_t spent_units = -spent.amount.minor_units();
      row.refund_note = tr("Refunded %1 of %2")
                            .arg(FormatMinorUnits(total->second, digits),
                                 FormatMinorUnits(spent_units, digits));
      row.over_refunded = total->second > spent_units;
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

core::OperationFilter JournalModel::Filter() const {
  core::OperationFilter filter{.order = core::OperationOrder::kNewestFirst};
  if (account_id_ >= 0) {
    filter.account_id = core::AccountId(account_id_);
  }
  if (person_id_ >= 0) {
    filter.person_id = core::PersonId(person_id_);
  }
  if (category_id_ >= 0) {
    filter.category_id = core::CategoryId(category_id_);
  }
  if (label_id_ >= 0) {
    filter.label_id = core::LabelId(label_id_);
  }
  if (searching()) {
    // The whole history; one more than shown tells whether it was cut.
    filter.comment_contains = comment_text_.trimmed().toStdString();
    filter.limit = kSearchLimit + 1;
  } else {
    filter.from = month_ / std::chrono::day{1};
    filter.to = std::chrono::year_month_day{month_ / std::chrono::last};
  }
  return filter;
}

QString JournalModel::DayText(std::chrono::year_month_day date) const {
  const std::chrono::year_month_day today = today_();
  if (date == today) {
    return tr("Today");
  }
  if (date == std::chrono::year_month_day{std::chrono::sys_days{today} -
                                          std::chrono::days{1}}) {
    return tr("Yesterday");
  }
  return QLocale().toString(ToQDate(date),
                            date.year() == today.year()
                                ? QStringLiteral("ddd, d MMM")
                                : QStringLiteral("ddd, d MMM yyyy"));
}

}  // namespace mymoney::ui
