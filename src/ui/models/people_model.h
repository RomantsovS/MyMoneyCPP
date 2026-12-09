#ifndef MYMONEY_UI_MODELS_PEOPLE_MODEL_H_
#define MYMONEY_UI_MODELS_PEOPLE_MODEL_H_

#include <chrono>
#include <functional>
#include <map>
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

#include "core/account.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/person_repository.h"
#include "core/services/balance_service.h"
#include "core/services/conversion_service.h"
#include "core/strong_id.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The People tab (ADR-0023): each person with their non-zero debts, one line
// per currency ("owes you 30.00 EUR", "you owe 12.00 USD"), and two totals in
// the display currency: what you are owed and what you owe. Archived people
// are hidden unless showArchived is on.
class PeopleModel : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(bool showArchived READ showArchived WRITE setShowArchived NOTIFY
                 loaded FINAL)
  // The currency of the totals: the Accounts page's display currency
  // (main.cpp passes it on whenever that page reloads).
  Q_PROPERTY(QString displayCurrency READ displayCurrency WRITE
                 setDisplayCurrency NOTIFY loaded FINAL)
  // "85.00 EUR" (exact) or "≈ 85.00 EUR" (converted); empty when zero.
  Q_PROPERTY(QString owedToYou READ owedToYou NOTIFY loaded FINAL)
  Q_PROPERTY(QString youOwe READ youOwe NOTIFY loaded FINAL)
  // What the totals leave out: "without USDT (no rate)".
  Q_PROPERTY(QString totalsNote READ totalsNote NOTIFY loaded FINAL)
  Q_PROPERTY(QString errorText READ errorText NOTIFY loaded FINAL)

 public:
  // The roles QML reads, by name (see roleNames()). Qt passes roles as int.
  static constexpr int kPersonIdRole = Qt::UserRole + 1;
  static constexpr int kNameRole = Qt::UserRole + 2;
  // One line per non-zero debt; empty: no debts.
  static constexpr int kDebtsRole = Qt::UserRole + 3;
  static constexpr int kArchivedRole = Qt::UserRole + 4;
  // Someone owes you (green) rather than you owe them.
  static constexpr int kOwesYouRole = Qt::UserRole + 5;

  using Today = std::function<std::chrono::year_month_day()>;

  // The repositories and services are not owned and must outlive the model.
  // Call reload() to fill it.
  PeopleModel(core::PersonRepository* persons,
              core::AccountRepository* accounts,
              core::CurrencyRepository* currencies,
              core::BalanceService* balances,
              core::ConversionService* conversion, Today today,
              QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static PeopleModel* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  // Without a default argument (Google style); call rowCount({}).
  [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index,
                              int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

  [[nodiscard]] bool showArchived() const { return show_archived_; }
  void setShowArchived(bool show);
  [[nodiscard]] QString displayCurrency() const { return display_currency_; }
  void setDisplayCurrency(const QString& code);
  [[nodiscard]] QString owedToYou() const { return owed_to_you_; }
  [[nodiscard]] QString youOwe() const { return you_owe_; }
  [[nodiscard]] QString totalsNote() const { return totals_note_; }
  // Empty unless the last reload() failed.
  [[nodiscard]] QString errorText() const { return error_text_; }

  // Reads the people, their debt accounts and balances again.
  Q_INVOKABLE void reload();

 signals:
  void loaded();

 private:
  struct Row {
    core::PersonId id;
    QString name;
    QStringList debts;
    bool archived;
    bool owes_you;  // the sum of the debts, in any currency, is positive
  };

  // Positive totals per currency.
  using Totals = std::map<core::CurrencyCode, core::Money>;

  // The rows and the positive totals per currency of what you are owed and
  // what you owe.
  [[nodiscard]] core::Status LoadRows(std::vector<Row>& rows, Totals& owed,
                                      Totals& owe) const;
  // Adds the person's non-zero debts to `row` and to the totals.
  [[nodiscard]] core::Status AddDebts(const std::vector<core::Account>& debts,
                                      Row& row, Totals& owed,
                                      Totals& owe) const;
  // "60.00 EUR" if it is one amount in the display currency, otherwise the
  // converted sum "≈ 65.00 EUR"; the currencies without a rate go to
  // `missing`.
  [[nodiscard]] QString TotalText(const Totals& totals, QStringList& missing);

  core::PersonRepository* persons_;
  core::AccountRepository* accounts_;
  core::CurrencyRepository* currencies_;
  core::BalanceService* balances_;
  core::ConversionService* conversion_;
  Today today_;

  bool show_archived_ = false;
  QString display_currency_;
  std::vector<Row> rows_;
  Totals owed_totals_;
  Totals owe_totals_;
  QString owed_to_you_;
  QString you_owe_;
  QString totals_note_;
  QString error_text_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_MODELS_PEOPLE_MODEL_H_
