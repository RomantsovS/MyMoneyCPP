#ifndef MYMONEY_UI_MODELS_ACCOUNT_PICKER_MODEL_H_
#define MYMONEY_UI_MODELS_ACCOUNT_PICKER_MODEL_H_

#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QtGlobal>
#include <QtQmlIntegration>

#include "core/error.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/person_repository.h"
#include "core/services/balance_service.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The accounts an operation may use: the active ones, in creation order
// (ADR-0017). Archived accounts get no new operations. A linked refund
// (ADR-0022) limits them to one currency. A transfer also offers people
// (ADR-0023), in a section of their own: a person's accounts with a debt
// ("Anna · USD"), then every active person ("Anna": a debt in the other
// account's currency, accountId -1).
class AccountPickerModel : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(QString errorText READ errorText NOTIFY loaded FINAL)
  // Only accounts in this currency ("EUR"); empty: any. Takes effect on
  // reload().
  Q_PROPERTY(QString currencyCode READ currencyCode WRITE setCurrencyCode NOTIFY
                 loaded FINAL)
  // Offer people too (a transfer). Takes effect on reload().
  Q_PROPERTY(bool includePeople READ includePeople WRITE setIncludePeople NOTIFY
                 loaded FINAL)

 public:
  // The roles QML reads, by name (see roleNames()). Qt passes roles as int.
  static constexpr int kAccountIdRole = Qt::UserRole + 1;
  static constexpr int kNameRole = Qt::UserRole + 2;
  static constexpr int kCurrencyRole = Qt::UserRole + 3;
  static constexpr int kPersonIdRole = Qt::UserRole + 4;  // -1: your account
  static constexpr int kSectionRole = Qt::UserRole + 5;   // "Accounts"...

  // The repositories and the service are not owned and must outlive the
  // model. Call reload() to fill it.
  AccountPickerModel(core::AccountRepository* accounts,
                     core::PersonRepository* persons,
                     core::BalanceService* balances, QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static AccountPickerModel* create(QQmlEngine* qml_engine,
                                    QJSEngine* js_engine);

  // Without a default argument (Google style); call rowCount({}).
  [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index,
                              int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

  // Empty unless the last reload() failed.
  [[nodiscard]] QString errorText() const { return error_text_; }
  [[nodiscard]] QString currencyCode() const { return currency_code_; }
  void setCurrencyCode(const QString& code) { currency_code_ = code; }
  [[nodiscard]] bool includePeople() const { return include_people_; }
  void setIncludePeople(bool include) { include_people_ = include; }

  Q_INVOKABLE void reload();

 signals:
  void loaded();

 private:
  struct Row {
    qint64 account_id;  // -1: a person without an account in this currency
    qint64 person_id;   // -1: your own account
    QString name;
    QString currency;
    QString section;
  };

  // Appends the people's rows; an error is returned, not stored.
  [[nodiscard]] core::Status AppendPeople(std::vector<Row>& rows);

  core::AccountRepository* accounts_;
  core::PersonRepository* persons_;
  core::BalanceService* balances_;
  std::vector<Row> rows_;
  QString error_text_;
  QString currency_code_;
  bool include_people_ = false;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_MODELS_ACCOUNT_PICKER_MODEL_H_
