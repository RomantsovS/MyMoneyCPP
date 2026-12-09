#include "ui/models/people_model.h"

#include <cstddef>
#include <expected>
#include <map>
#include <utility>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QJSEngine>
#include <QModelIndex>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QUtf8StringView>
#include <QVariant>

#include "core/account.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/person_repository.h"
#include "core/services/balance_service.h"
#include "core/services/conversion_service.h"
#include "core/strong_id.h"
#include "ui/money_format.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {
namespace {

void AddTo(std::map<core::CurrencyCode, core::Money>& totals,
           const core::Money& amount) {
  if (auto [total, inserted] = totals.try_emplace(amount.currency(), amount);
      !inserted) {
    total->second += amount;
  }
}

}  // namespace

PeopleModel::PeopleModel(core::PersonRepository* persons,
                         core::AccountRepository* accounts,
                         core::CurrencyRepository* currencies,
                         core::BalanceService* balances,
                         core::ConversionService* conversion, Today today,
                         QObject* parent)
    : QAbstractListModel(parent),
      persons_(persons),
      accounts_(accounts),
      currencies_(currencies),
      balances_(balances),
      conversion_(conversion),
      today_(std::move(today)) {
  core::Check(persons_ != nullptr && accounts_ != nullptr &&
                  currencies_ != nullptr && balances_ != nullptr &&
                  conversion_ != nullptr && today_ != nullptr,
              "PeopleModel needs its repositories, services and today");
}

PeopleModel* PeopleModel::create(QQmlEngine* qml_engine,
                                 QJSEngine* /*js_engine*/) {
  return SingletonInstance<PeopleModel>::ForEngine(qml_engine);
}

int PeopleModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant PeopleModel::data(const QModelIndex& index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row& row = rows_.at(static_cast<std::size_t>(index.row()));
  switch (role) {
    case kPersonIdRole:
      return QVariant::fromValue(static_cast<qint64>(row.id.value()));
    case Qt::DisplayRole:
    case kNameRole:
      return row.name;
    case kDebtsRole:
      return row.debts;
    case kArchivedRole:
      return row.archived;
    case kOwesYouRole:
      return row.owes_you;
    default:
      return {};
  }
}

QHash<int, QByteArray> PeopleModel::roleNames() const {
  return {
      {kPersonIdRole, "personId"}, {kNameRole, "name"},
      {kDebtsRole, "debts"},       {kArchivedRole, "archived"},
      {kOwesYouRole, "owesYou"},
  };
}

void PeopleModel::setShowArchived(bool show) {
  if (show != show_archived_) {
    show_archived_ = show;
    reload();
  }
}

void PeopleModel::setDisplayCurrency(const QString& code) {
  if (code != display_currency_) {
    display_currency_ = code;
    reload();
  }
}

void PeopleModel::reload() {
  std::vector<Row> rows;
  Totals owed;
  Totals owe;
  const core::Status status = LoadRows(rows, owed, owe);

  beginResetModel();
  if (status) {
    rows_ = std::move(rows);
    owed_totals_ = std::move(owed);
    owe_totals_ = std::move(owe);
    error_text_.clear();
  } else {
    rows_.clear();
    owed_totals_.clear();
    owe_totals_.clear();
    error_text_ = QString::fromStdString(status.error().message);
  }
  endResetModel();

  QStringList missing;
  owed_to_you_ = TotalText(owed_totals_, missing);
  you_owe_ = TotalText(owe_totals_, missing);
  missing.removeDuplicates();
  totals_note_ =
      missing.isEmpty()
          ? QString()
          : tr("without %1 (no rate)").arg(missing.join(QStringLiteral(", ")));
  emit loaded();
}

core::Status PeopleModel::LoadRows(std::vector<Row>& rows, Totals& owed,
                                   Totals& owe) const {
  const core::Result<std::vector<core::Person>> persons = persons_->List();
  if (!persons) {
    return std::unexpected(persons.error());
  }
  const core::Result<std::vector<core::Account>> debts =
      accounts_->ListDebtAccounts();
  if (!debts) {
    return std::unexpected(debts.error());
  }
  for (const core::Person& person : *persons) {
    if (person.archived && !show_archived_) {
      continue;
    }
    Row row{
        .id = person.id,
        .name = QString::fromStdString(person.name),
        .debts = {},
        .archived = person.archived,
        .owes_you = false,
    };
    if (core::Status added = AddDebts(*debts, row, owed, owe); !added) {
      return added;
    }
    rows.push_back(std::move(row));
  }
  return {};
}

core::Status PeopleModel::AddDebts(const std::vector<core::Account>& debts,
                                   Row& row, Totals& owed, Totals& owe) const {
  bool owes_you = false;
  bool you_owe = false;
  for (const core::Account& account : debts) {
    if (account.person_id != row.id) {
      continue;
    }
    const core::Result<core::Money> balance = balances_->GetBalance(account.id);
    if (!balance) {
      return std::unexpected(balance.error());
    }
    if (balance->minor_units() == 0) {
      continue;
    }
    const core::Result<core::Currency> currency =
        currencies_->Get(account.currency);
    if (!currency) {
      return std::unexpected(currency.error());
    }
    const bool positive = balance->minor_units() > 0;
    const core::Money amount = positive ? *balance : -*balance;
    const QString text = FormatMoney(amount, currency->minor_digits());
    row.debts.append(positive ? tr("owes you %1").arg(text)
                              : tr("you owe %1").arg(text));
    AddTo(positive ? owed : owe, amount);
    (positive ? owes_you : you_owe) = true;
  }
  row.owes_you = owes_you && !you_owe;
  return {};
}

QString PeopleModel::TotalText(const Totals& totals, QStringList& missing) {
  if (totals.empty()) {
    return {};
  }
  // The amounts as they are: "60.00 EUR, 5.00 USDT".
  QStringList parts;
  std::vector<core::Money> amounts;
  for (const auto& [code, total] : totals) {
    const core::Result<core::Currency> currency = currencies_->Get(code);
    parts.append(currency ? FormatMoney(total, currency->minor_digits())
                          : QUtf8StringView(code.code()).toString());
    amounts.push_back(total);
  }
  QString exact = parts.join(QStringLiteral(", "));
  const core::Result<core::CurrencyCode> target =
      core::CurrencyCode::Parse(display_currency_.toStdString());
  // One amount in the display currency, or no display currency yet.
  if (!target || (totals.size() == 1 && totals.begin()->first == *target)) {
    return exact;
  }
  const core::Result<core::ConvertedSum> sum =
      conversion_->ConvertSum(amounts, *target, today_());
  const core::Result<core::Currency> currency = currencies_->Get(*target);
  if (!sum || !currency) {
    return exact;
  }
  for (const core::Money& amount : sum->unconverted) {
    missing.append(QUtf8StringView(amount.currency().code()).toString());
  }
  // Nothing could be converted: no sum to show.
  if (sum->unconverted.size() == amounts.size()) {
    return exact;
  }
  return QStringLiteral("≈ %1").arg(
      FormatMoney(sum->total, currency->minor_digits()));
}

}  // namespace mymoney::ui
