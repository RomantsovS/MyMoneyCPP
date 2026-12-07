#include "ui/models/currency_rates_model.h"

#include <chrono>
#include <cstddef>
#include <expected>
#include <optional>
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
#include <QUtf8StringView>
#include <QVariant>

#include "core/check.h"
#include "core/currency.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/rate_feed.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "ui/rate_text.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {

CurrencyRatesModel::CurrencyRatesModel(core::CurrencyRepository* currencies,
                                       core::ExchangeRateRepository* rates,
                                       Today today, QObject* parent)
    : QAbstractListModel(parent),
      currencies_(currencies),
      rates_(rates),
      today_(std::move(today)) {
  core::Check(currencies_ != nullptr && rates_ != nullptr && today_,
              "CurrencyRatesModel needs its repositories and a clock");
}

CurrencyRatesModel* CurrencyRatesModel::create(QQmlEngine* qml_engine,
                                               QJSEngine* /*js_engine*/) {
  return SingletonInstance<CurrencyRatesModel>::ForEngine(qml_engine);
}

int CurrencyRatesModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant CurrencyRatesModel::data(const QModelIndex& index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row& row = rows_.at(static_cast<std::size_t>(index.row()));
  const std::optional<core::ExchangeRate>& rate = row.latest;
  switch (role) {
    case Qt::DisplayRole:
    case kCodeRole:
      return QUtf8StringView(row.code.code()).toString();
    case kRootRole:
      return row.code == core::kRootCurrency;
    case kRateTextRole:
      return rate.has_value()
                 ? QString::fromStdString(core::DescribeRate(*rate))
                 : QString();
    case kRateInfoRole:
      return rate.has_value()
                 ? QStringLiteral("%1, %2").arg(RateOriginName(rate->origin()),
                                                FormatRateDate(rate->date()))
                 : QString();
    case kOldRole:
      return rate.has_value() &&
             core::IsRateOld(rate->date(), row.source, today_on_reload_);
    case kSourceRole:
      return RateSourceName(row.source);
    default:
      return {};
  }
}

QHash<int, QByteArray> CurrencyRatesModel::roleNames() const {
  return {
      {kCodeRole, "code"},         {kRootRole, "root"},
      {kRateTextRole, "rateText"}, {kRateInfoRole, "rateInfo"},
      {kOldRole, "old"},           {kSourceRole, "source"},
  };
}

void CurrencyRatesModel::reload() {
  const std::chrono::year_month_day today = today_();
  std::vector<Row> rows;
  const core::Status status = currencies_->List().and_then(
      [&](const std::vector<core::Currency>& currencies) -> core::Status {
        for (const core::Currency& currency : currencies) {
          const core::Result<std::optional<core::ExchangeRate>> latest =
              rates_->GetLatest(currency.code(), today);
          if (!latest) {
            return std::unexpected(latest.error());
          }
          rows.push_back({
              .code = currency.code(),
              .source = currency.rate_source(),
              .latest = *latest,
          });
        }
        return {};
      });

  beginResetModel();
  if (status) {
    rows_ = std::move(rows);
    error_text_.clear();
  } else {
    rows_.clear();
    error_text_ = QString::fromStdString(status.error().message);
  }
  today_on_reload_ = today;
  endResetModel();
  emit loaded();
}

}  // namespace mymoney::ui
