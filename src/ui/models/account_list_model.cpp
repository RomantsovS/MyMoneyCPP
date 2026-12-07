#include "ui/models/account_list_model.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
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
#include "core/rate_feed.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/setting_repository.h"
#include "core/services/balance_service.h"
#include "core/services/conversion_service.h"
#include "ui/money_format.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {

AccountListModel::AccountListModel(core::AccountRepository* accounts,
                                   core::CurrencyRepository* currencies,
                                   core::BalanceService* balances,
                                   core::ConversionService* conversion,
                                   core::SettingRepository* settings,
                                   Today today, QObject* parent)
    : QAbstractListModel(parent),
      accounts_(accounts),
      currencies_(currencies),
      balances_(balances),
      conversion_(conversion),
      settings_(settings),
      today_(std::move(today)) {
  core::Check(accounts_ != nullptr && currencies_ != nullptr &&
                  balances_ != nullptr && conversion_ != nullptr &&
                  settings_ != nullptr && today_,
              "AccountListModel needs its repositories, services and a clock");
}

AccountListModel* AccountListModel::create(QQmlEngine* qml_engine,
                                           QJSEngine* /*js_engine*/) {
  return SingletonInstance<AccountListModel>::ForEngine(qml_engine);
}

int AccountListModel::rowCount(const QModelIndex& parent) const {
  // A list has rows only under the invisible root.
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant AccountListModel::data(const QModelIndex& index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row& row = rows_.at(static_cast<std::size_t>(index.row()));
  switch (role) {
    case kAccountIdRole:
      return QVariant::fromValue(static_cast<qint64>(row.id.value()));
    case Qt::DisplayRole:
    case kNameRole:
      return row.name;
    case kCurrencyRole:
      return QString::fromUtf8(row.balance.currency().code());
    case kBalanceTextRole:
      return FormatMoney(row.balance, row.minor_digits);
    case kArchivedRole:
      return row.archived;
    default:
      return {};
  }
}

QHash<int, QByteArray> AccountListModel::roleNames() const {
  return {{kAccountIdRole, "accountId"},
          {kNameRole, "name"},
          {kCurrencyRole, "currency"},
          {kBalanceTextRole, "balanceText"},
          {kArchivedRole, "archived"}};
}

QString AccountListModel::displayCurrency() const {
  return display_.has_value()
             ? QUtf8StringView(display_->code.code()).toString()
             : QString();
}

void AccountListModel::setShowArchived(bool show) {
  if (show == show_archived_) {
    return;
  }
  show_archived_ = show;
  emit showArchivedChanged();
  ApplyFilter();
}

void AccountListModel::reload() {
  std::vector<Row> rows;
  // Read every account's currency only once.
  std::map<std::string, int, std::less<>> minor_digits;
  const core::Status status = accounts_->List().and_then(
      [&](const std::vector<core::Account>& accounts) -> core::Status {
        for (const core::Account& account : accounts) {
          const std::string code(account.currency.code());
          if (!minor_digits.contains(code)) {
            const core::Result<core::Currency> currency =
                currencies_->Get(account.currency);
            if (!currency) {
              return std::unexpected(currency.error());
            }
            minor_digits.emplace(code, currency->minor_digits());
          }
          const core::Result<core::Money> balance =
              balances_->GetBalance(account.id);
          if (!balance) {
            return std::unexpected(balance.error());
          }
          rows.push_back({.id = account.id,
                          .name = QString::fromStdString(account.name),
                          .balance = *balance,
                          .minor_digits = minor_digits.at(code),
                          .archived = account.archived});
        }
        return {};
      });

  const core::Result<std::optional<Target>> display =
      status.and_then([&] { return StoredDisplayCurrency(); });
  if (display) {
    all_rows_ = std::move(rows);
    stored_display_ = *display;
    error_text_.clear();
  } else {
    all_rows_.clear();
    stored_display_.reset();
    error_text_ = QString::fromStdString(display.error().message);
  }
  ApplyFilter();
}

void AccountListModel::setDisplayCurrency(const QString& code) {
  core::Result<Target> target =
      core::CurrencyCode::Parse(code.toStdString())
          .and_then([&](core::CurrencyCode parsed) {
            return currencies_->Get(parsed);
          })
          .and_then([&](const core::Currency& currency) {
            return settings_->Set(kDisplayCurrencyKey, currency.code().code())
                .transform([&] {
                  return Target{
                      .code = currency.code(),
                      .minor_digits = currency.minor_digits(),
                  };
                });
          });
  if (!target) {
    converted_note_ = QString::fromStdString(target.error().message);
    emit loaded();
    return;
  }
  stored_display_ = *target;
  ApplyFilter();
}

core::Result<std::optional<AccountListModel::Target>>
AccountListModel::StoredDisplayCurrency() {
  const core::Result<std::optional<std::string>> text =
      settings_->Get(kDisplayCurrencyKey);
  if (!text) {
    return std::unexpected(text.error());
  }
  if (!text->has_value()) {
    return std::nullopt;
  }
  // A setting that names no known currency is ignored.
  const core::Result<core::Currency> currency =
      core::CurrencyCode::Parse(**text).and_then(
          [&](core::CurrencyCode code) { return currencies_->Get(code); });
  if (!currency) {
    if (currency.error().code == core::ErrorCode::kStorage) {
      return std::unexpected(currency.error());
    }
    return std::nullopt;
  }
  return Target{
      .code = currency->code(),
      .minor_digits = currency->minor_digits(),
  };
}

void AccountListModel::ApplyFilter() {
  beginResetModel();
  rows_.clear();
  // Per currency: the sum and the number of decimal places, by code.
  std::map<std::string, std::pair<core::Money, int>, std::less<>> totals;
  for (const Row& row : all_rows_) {
    if (row.archived && !show_archived_) {
      continue;
    }
    rows_.push_back(row);
    const std::string code(row.balance.currency().code());
    if (const auto it = totals.find(code); it != totals.end()) {
      it->second.first = it->second.first + row.balance;
    } else {
      totals.emplace(code, std::pair{row.balance, row.minor_digits});
    }
  }
  endResetModel();

  totals_.clear();
  std::vector<Target> currencies;
  std::vector<core::Money> amounts;
  for (const auto& [code, total] : totals) {
    totals_.append(FormatMoney(total.first, total.second));
    currencies.push_back(
        {.code = total.first.currency(), .minor_digits = total.second});
    amounts.push_back(total.first);
  }
  Convert(currencies, amounts);
  emit loaded();
}

void AccountListModel::Convert(const std::vector<Target>& currencies,
                               const std::vector<core::Money>& totals) {
  converted_total_.clear();
  converted_note_.clear();
  display_ = stored_display_;
  if (!display_.has_value() && !currencies.empty()) {
    const auto root =
        std::ranges::find(currencies, core::kRootCurrency, &Target::code);
    display_ = root != currencies.end() ? *root : currencies.front();
  }
  if (!display_.has_value() ||
      std::ranges::all_of(currencies, [&](const Target& currency) {
        return currency.code == display_->code;
      })) {
    return;
  }
  const core::Result<core::ConvertedSum> sum =
      conversion_->ConvertSum(totals, display_->code, today_());
  if (!sum) {
    converted_note_ = QString::fromStdString(sum.error().message);
    return;
  }
  converted_total_ = FormatMoney(sum->total, display_->minor_digits);
  if (!sum->unconverted.empty()) {
    QStringList codes;
    for (const core::Money& amount : sum->unconverted) {
      codes.append(QUtf8StringView(amount.currency().code()).toString());
    }
    converted_note_ =
        tr("without %1 (no rate)").arg(codes.join(QStringLiteral(", ")));
  }
}

}  // namespace mymoney::ui
