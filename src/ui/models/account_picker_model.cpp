#include "ui/models/account_picker_model.h"

#include <cstddef>
#include <expected>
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
#include <QVariant>
#include <QtGlobal>

#include "core/account.h"
#include "core/check.h"
#include "core/error.h"
#include "core/money.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/person_repository.h"
#include "core/services/balance_service.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {

AccountPickerModel::AccountPickerModel(core::AccountRepository* accounts,
                                       core::PersonRepository* persons,
                                       core::BalanceService* balances,
                                       QObject* parent)
    : QAbstractListModel(parent),
      accounts_(accounts),
      persons_(persons),
      balances_(balances) {
  core::Check(
      accounts_ != nullptr && persons_ != nullptr && balances_ != nullptr,
      "AccountPickerModel needs its repositories and BalanceService");
}

AccountPickerModel* AccountPickerModel::create(QQmlEngine* qml_engine,
                                               QJSEngine* /*js_engine*/) {
  return SingletonInstance<AccountPickerModel>::ForEngine(qml_engine);
}

int AccountPickerModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant AccountPickerModel::data(const QModelIndex& index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row& row = rows_.at(static_cast<std::size_t>(index.row()));
  switch (role) {
    case kAccountIdRole:
      return QVariant::fromValue(row.account_id);
    case Qt::DisplayRole:
    case kNameRole:
      return row.name;
    case kCurrencyRole:
      return row.currency;
    case kPersonIdRole:
      return QVariant::fromValue(row.person_id);
    case kSectionRole:
      return row.section;
    default:
      return {};
  }
}

QHash<int, QByteArray> AccountPickerModel::roleNames() const {
  return {
      {kAccountIdRole, "accountId"}, {kNameRole, "name"},
      {kCurrencyRole, "currency"},   {kPersonIdRole, "personId"},
      {kSectionRole, "section"},
  };
}

void AccountPickerModel::reload() {
  std::vector<Row> rows;
  const core::Status status =
      accounts_->List()
          .transform([&](const std::vector<core::Account>& accounts) {
            for (const core::Account& account : accounts) {
              const QString currency =
                  QString::fromUtf8(account.currency.code());
              if (!account.archived &&
                  (currency_code_.isEmpty() || currency == currency_code_)) {
                rows.push_back({
                    .account_id = account.id.value(),
                    .person_id = -1,
                    .name = QString::fromStdString(account.name),
                    .currency = currency,
                    .section = tr("Accounts"),
                });
              }
            }
          })
          .and_then([&] -> core::Status {
            return include_people_ ? AppendPeople(rows) : core::Status();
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
  emit loaded();
}

core::Status AccountPickerModel::AppendPeople(std::vector<Row>& rows) {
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
    if (person.archived) {
      continue;
    }
    const QString name = QString::fromStdString(person.name);
    // Their accounts with a debt: paying back in that currency.
    for (const core::Account& account : *debts) {
      if (account.person_id != person.id) {
        continue;
      }
      const core::Result<core::Money> balance =
          balances_->GetBalance(account.id);
      if (!balance) {
        return std::unexpected(balance.error());
      }
      if (balance->minor_units() != 0) {
        const QString currency = QString::fromUtf8(account.currency.code());
        rows.push_back({
            .account_id = account.id.value(),
            .person_id = person.id.value(),
            .name = QStringLiteral("%1 · %2").arg(name, currency),
            .currency = currency,
            .section = tr("People"),
        });
      }
    }
    rows.push_back({
        .account_id = -1,
        .person_id = person.id.value(),
        .name = name,
        .currency = {},
        .section = tr("People"),
    });
  }
  return {};
}

}  // namespace mymoney::ui
