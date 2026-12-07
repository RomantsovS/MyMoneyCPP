#ifndef MYMONEY_UI_MODELS_ACCOUNT_LIST_MODEL_H_
#define MYMONEY_UI_MODELS_ACCOUNT_LIST_MODEL_H_

#include <chrono>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QtQmlIntegration>

#include "core/currency_code.h"
#include "core/money.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/setting_repository.h"
#include "core/services/balance_service.h"
#include "core/services/conversion_service.h"
#include "core/strong_id.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The accounts with their current balances, for the Accounts page
// (ADR-0016). Archived accounts are hidden unless showArchived is on.
// totals holds one line per currency of the shown accounts; convertedTotal
// is all of them in the display currency (ADR-0020).
class AccountListModel : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(bool showArchived READ showArchived WRITE setShowArchived NOTIFY
                 showArchivedChanged FINAL)
  Q_PROPERTY(QStringList totals READ totals NOTIFY loaded FINAL)
  Q_PROPERTY(QString errorText READ errorText NOTIFY loaded FINAL)
  // The currency of the converted total: the stored setting, otherwise EUR
  // if an account uses it, otherwise the first currency of the totals.
  Q_PROPERTY(QString displayCurrency READ displayCurrency NOTIFY loaded FINAL)
  // The totals converted into the display currency and summed with today's
  // rates. Empty when every shown account is in that currency already.
  Q_PROPERTY(QString convertedTotal READ convertedTotal NOTIFY loaded FINAL)
  // What the converted total leaves out: "without USDT (no rate)", or why
  // it could not be computed.
  Q_PROPERTY(QString convertedNote READ convertedNote NOTIFY loaded FINAL)

 public:
  // The roles QML reads, by name (see roleNames()). Qt passes roles as int.
  static constexpr int kAccountIdRole = Qt::UserRole + 1;
  static constexpr int kNameRole = Qt::UserRole + 2;
  static constexpr int kCurrencyRole = Qt::UserRole + 3;
  static constexpr int kBalanceTextRole = Qt::UserRole + 4;
  static constexpr int kArchivedRole = Qt::UserRole + 5;

  // The setting that holds the display currency's code.
  static constexpr std::string_view kDisplayCurrencyKey = "display_currency";

  using Today = std::function<std::chrono::year_month_day()>;

  // The repositories and services are not owned and must outlive the model.
  // Call reload() to fill it.
  AccountListModel(core::AccountRepository* accounts,
                   core::CurrencyRepository* currencies,
                   core::BalanceService* balances,
                   core::ConversionService* conversion,
                   core::SettingRepository* settings, Today today,
                   QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static AccountListModel* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  // Without a default argument (Google style); call rowCount({}).
  [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index,
                              int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

  [[nodiscard]] bool showArchived() const { return show_archived_; }
  void setShowArchived(bool show);
  [[nodiscard]] QStringList totals() const { return totals_; }
  // Empty unless the last reload() failed.
  [[nodiscard]] QString errorText() const { return error_text_; }
  [[nodiscard]] QString displayCurrency() const;
  [[nodiscard]] QString convertedTotal() const { return converted_total_; }
  [[nodiscard]] QString convertedNote() const { return converted_note_; }

  // Reads all accounts, their balances and the rates again.
  Q_INVOKABLE void reload();
  // Stores `code` as the display currency and converts into it.
  Q_INVOKABLE void setDisplayCurrency(const QString& code);

 signals:
  void showArchivedChanged();
  // After every reload() or filter change: totals and errorText may differ.
  void loaded();

 private:
  struct Row {
    core::AccountId id;
    QString name;
    core::Money balance;
    int minor_digits;
    bool archived;
  };

  // A currency's code and number of decimal places.
  struct Target {
    core::CurrencyCode code;
    int minor_digits;
  };

  // Shows the rows of all_rows_ that pass the filter and computes totals_
  // and the converted total.
  void ApplyFilter();
  // The display currency stored in the settings, if it is a known currency.
  [[nodiscard]] core::Result<std::optional<Target>> StoredDisplayCurrency();
  // Fills converted_total_ and converted_note_ from the per-currency totals.
  void Convert(const std::vector<Target>& currencies,
               const std::vector<core::Money>& totals);

  core::AccountRepository* accounts_;
  core::CurrencyRepository* currencies_;
  core::BalanceService* balances_;
  core::ConversionService* conversion_;
  core::SettingRepository* settings_;
  Today today_;

  bool show_archived_ = false;
  std::vector<Row> all_rows_;
  std::vector<Row> rows_;  // the shown rows
  QStringList totals_;
  QString error_text_;
  std::optional<Target> stored_display_;  // read by reload()
  std::optional<Target> display_;         // the one in use
  QString converted_total_;
  QString converted_note_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_MODELS_ACCOUNT_LIST_MODEL_H_
