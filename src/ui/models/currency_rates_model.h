#ifndef MYMONEY_UI_MODELS_CURRENCY_RATES_MODEL_H_
#define MYMONEY_UI_MODELS_CURRENCY_RATES_MODEL_H_

#include <chrono>
#include <functional>
#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QtQmlIntegration>

#include "core/currency.h"
#include "core/currency_code.h"
#include "core/exchange_rate.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The Currencies page (ADR-0020): every currency with its latest rate as
// published, where that rate came from and when, and the currency's rate
// source. A rate older than a week is marked (not for Off).
class CurrencyRatesModel : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(QString errorText READ errorText NOTIFY loaded FINAL)

 public:
  // The roles QML reads, by name (see roleNames()). Qt passes roles as int.
  static constexpr int kCodeRole = Qt::UserRole + 1;
  // True for EUR, the root of all rates: it has no rate itself.
  static constexpr int kRootRole = Qt::UserRole + 2;
  // "1 EUR = 1.0801 USD"; empty without a rate.
  static constexpr int kRateTextRole = Qt::UserRole + 3;
  // "ECB, 4 Dec 2026"; empty without a rate.
  static constexpr int kRateInfoRole = Qt::UserRole + 4;
  static constexpr int kOldRole = Qt::UserRole + 5;
  // "Auto", "ECB", "CBR", "Manual", "Off".
  static constexpr int kSourceRole = Qt::UserRole + 6;

  using Today = std::function<std::chrono::year_month_day()>;

  // The repositories are not owned and must outlive the model. Call reload()
  // to fill it.
  CurrencyRatesModel(core::CurrencyRepository* currencies,
                     core::ExchangeRateRepository* rates, Today today,
                     QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static CurrencyRatesModel* create(QQmlEngine* qml_engine,
                                    QJSEngine* js_engine);

  // Without a default argument (Google style); call rowCount({}).
  [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index,
                              int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

  // Empty unless the last reload() failed.
  [[nodiscard]] QString errorText() const { return error_text_; }

  Q_INVOKABLE void reload();

 signals:
  void loaded();

 private:
  // cppcoreguidelines-pro-type-member-init reports `code` and `source` as
  // uninitialized in translation units that never create a Row: a false
  // positive - CurrencyCode has no default constructor, so neither has Row.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
  struct Row {
    core::CurrencyCode code;
    core::RateSource source;
    std::optional<core::ExchangeRate> latest;
  };

  core::CurrencyRepository* currencies_;
  core::ExchangeRateRepository* rates_;
  Today today_;

  std::vector<Row> rows_;
  std::chrono::year_month_day today_on_reload_{};
  QString error_text_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_MODELS_CURRENCY_RATES_MODEL_H_
