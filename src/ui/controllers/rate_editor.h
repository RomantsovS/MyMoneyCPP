#ifndef MYMONEY_UI_CONTROLLERS_RATE_EDITOR_H_
#define MYMONEY_UI_CONTROLLERS_RATE_EDITOR_H_

#include <chrono>
#include <functional>
#include <optional>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtQmlIntegration>

#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "core/services/rate_service.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The state behind a currency's page (ADR-0020): its recent rates, its rate
// source, and a manual rate for today ("units CODE = value QUOTE").
class RateEditor : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(QString code READ code NOTIFY changed FINAL)
  // EUR, the root of all rates: no rate and no rate source.
  Q_PROPERTY(bool root READ root NOTIFY changed FINAL)
  // A core::RateSource as int: the index in rateSourceNames.
  Q_PROPERTY(
      int rateSource READ rateSource WRITE setRateSource NOTIFY changed FINAL)
  Q_PROPERTY(QStringList rateSourceNames READ rateSourceNames CONSTANT FINAL)
  // The newest rates first, each {dateText, rateText, originText}.
  Q_PROPERTY(QVariantList history READ history NOTIFY changed FINAL)
  // The currencies a manual rate can be quoted in: all but this one.
  Q_PROPERTY(QStringList quoteChoices READ quoteChoices NOTIFY changed FINAL)
  Q_PROPERTY(QString quote READ quote WRITE setQuote NOTIFY changed FINAL)
  Q_PROPERTY(QString units READ units WRITE setUnits NOTIFY changed FINAL)
  Q_PROPERTY(QString value READ value WRITE setValue NOTIFY changed FINAL)
  // Every field of the manual rate is filled; the core checks the rest.
  Q_PROPERTY(bool valid READ valid NOTIFY changed FINAL)
  // Empty unless the last change failed.
  Q_PROPERTY(QString errorText READ errorText NOTIFY changed FINAL)

 public:
  // At most this many rates are shown, the newest.
  static constexpr int kHistoryLength = 30;

  using Today = std::function<std::chrono::year_month_day()>;

  // The repositories and the service are not owned and must outlive the
  // editor.
  RateEditor(core::CurrencyRepository* currencies,
             core::ExchangeRateRepository* rates, core::RateService* service,
             Today today, QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static RateEditor* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  [[nodiscard]] QString code() const;
  [[nodiscard]] bool root() const;
  [[nodiscard]] int rateSource() const {
    return static_cast<int>(rate_source_);
  }
  // Stores the rate source; saved() on success, errorText otherwise.
  void setRateSource(int source);
  // A member, not static: moc reads properties through the object.
  [[nodiscard]] QStringList rateSourceNames() const;
  [[nodiscard]] QVariantList history() const { return history_; }
  [[nodiscard]] QStringList quoteChoices() const { return quote_choices_; }
  [[nodiscard]] QString quote() const { return quote_; }
  void setQuote(const QString& quote);
  [[nodiscard]] QString units() const { return units_; }
  void setUnits(const QString& units);
  [[nodiscard]] QString value() const { return value_; }
  void setValue(const QString& value);
  [[nodiscard]] bool valid() const;
  [[nodiscard]] QString errorText() const { return error_text_; }

  // Shows the currency `code`. The manual rate starts like its latest rate
  // (quote and units), or 1 unit in EUR.
  Q_INVOKABLE void open(const QString& code);
  // Stores the manual rate for today. True and saved() on success; false
  // and errorText otherwise.
  Q_INVOKABLE bool addRate();

 signals:
  void changed();
  // A rate or the rate source changed: the lists show the new state.
  void saved();

 private:
  // Reads the currency, its rates and the other currencies.
  [[nodiscard]] core::Status Load(core::CurrencyCode code);
  // The manual rate of the form, for today.
  [[nodiscard]] core::Result<core::ExchangeRate::Fields> ManualRate() const;
  void SetField(QString& field, const QString& value);

  core::CurrencyRepository* currencies_;
  core::ExchangeRateRepository* rates_;
  core::RateService* service_;
  Today today_;

  std::optional<core::CurrencyCode> code_;
  core::RateSource rate_source_ = core::RateSource::kAuto;
  QVariantList history_;
  QStringList quote_choices_;
  QString quote_;
  QString units_;
  QString value_;
  QString error_text_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_CONTROLLERS_RATE_EDITOR_H_
