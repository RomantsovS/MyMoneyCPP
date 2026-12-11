#ifndef MYMONEY_UI_MODELS_JOURNAL_MODEL_H_
#define MYMONEY_UI_MODELS_JOURNAL_MODEL_H_

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QtGlobal>
#include <QtQmlIntegration>

#include "core/operation.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/strong_id.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The Journal tab (ADR-0019): the operations of one month, newest first, with
// a day text for the ListView sections. Filters: an account, a person (any
// of their debt accounts, ADR-0023), a category or group, a label
// (ADR-0024) and a comment text. While a comment text is set the month is
// ignored: the whole history is searched, at most kSearchLimit results. The
// filters run in SQL (OperationFilter); every change reloads the model.
class JournalModel : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(int year READ year NOTIFY loaded FINAL)
  Q_PROPERTY(int month READ month NOTIFY loaded FINAL)  // 1..12
  Q_PROPERTY(QString monthTitle READ monthTitle NOTIFY loaded FINAL)
  // -1: any account / any category.
  Q_PROPERTY(
      qint64 accountId READ accountId WRITE setAccountId NOTIFY loaded FINAL)
  Q_PROPERTY(QString accountName READ accountName NOTIFY loaded FINAL)
  // -1: anyone. Set by the People tab and the filter dialog.
  Q_PROPERTY(
      qint64 personId READ personId WRITE setPersonId NOTIFY loaded FINAL)
  Q_PROPERTY(QString personName READ personName NOTIFY loaded FINAL)
  Q_PROPERTY(
      qint64 categoryId READ categoryId WRITE setCategoryId NOTIFY loaded FINAL)
  Q_PROPERTY(QString categoryName READ categoryName NOTIFY loaded FINAL)
  // -1: any label. Set by the Labels page and the filter dialog.
  Q_PROPERTY(qint64 labelId READ labelId WRITE setLabelId NOTIFY loaded FINAL)
  Q_PROPERTY(QString labelName READ labelName NOTIFY loaded FINAL)
  Q_PROPERTY(QString commentText READ commentText WRITE setCommentText NOTIFY
                 loaded FINAL)
  // A comment text is set: the whole history is searched.
  Q_PROPERTY(bool searching READ searching NOTIFY loaded FINAL)
  // The search found more than kSearchLimit operations; the newest are shown.
  Q_PROPERTY(bool truncated READ truncated NOTIFY loaded FINAL)
  Q_PROPERTY(int searchLimit READ searchLimit CONSTANT FINAL)
  // For the filter pickers: maps {id, name}, starting with "any" (-1).
  // Accounts include archived ones; categories include groups (a group
  // filters all of its categories).
  Q_PROPERTY(
      QVariantList accountChoices READ accountChoices NOTIFY loaded FINAL)
  Q_PROPERTY(
      QVariantList categoryChoices READ categoryChoices NOTIFY loaded FINAL)
  // "Anyone", then every person, archived ones too.
  Q_PROPERTY(QVariantList personChoices READ personChoices NOTIFY loaded FINAL)
  // "Any label", then every label, archived ones too.
  Q_PROPERTY(QVariantList labelChoices READ labelChoices NOTIFY loaded FINAL)
  Q_PROPERTY(QString errorText READ errorText NOTIFY loaded FINAL)

 public:
  static constexpr int kSearchLimit = 200;

  // The roles QML reads, by name (see roleNames()). Qt passes roles as int.
  static constexpr int kOperationIdRole = Qt::UserRole + 1;
  static constexpr int kDayTextRole = Qt::UserRole + 2;  // the section
  // The category ("Refund · category" for a refund, ADR-0022) or "a → b".
  static constexpr int kTitleRole = Qt::UserRole + 3;
  static constexpr int kAccountRole = Qt::UserRole + 4;  // empty: transfer
  static constexpr int kAmountTextRole = Qt::UserRole + 5;
  static constexpr int kKindRole = Qt::UserRole + 6;  // expense/income/...
  static constexpr int kCommentRole = Qt::UserRole + 7;
  // An expense with refunds (ADR-0022): "Refunded 90.00 of 100.00", and
  // whether the refunds are more than the expense (the warning colour).
  static constexpr int kRefundNoteRole = Qt::UserRole + 8;
  static constexpr int kOverRefundedRole = Qt::UserRole + 9;
  // A joint expense (ADR-0023): "your share 30.00 · Anna 30.00, Boris 30.00".
  static constexpr int kSharesNoteRole = Qt::UserRole + 10;
  // The operation's labels (ADR-0024) by name: "Rome, Vacation 2026.08".
  static constexpr int kLabelsRole = Qt::UserRole + 11;

  using TodayFunction = std::function<std::chrono::year_month_day()>;

  // What a row needs to know about an account (used by reload()'s helpers).
  struct AccountInfo {
    QString name;  // "Anna · EUR" for a person's account
    int minor_digits;
    QString person;  // the person's name; empty for your own account
  };

  // The repositories are not owned and must outlive the model. `today` gives
  // the current date: the first month shown, "Today" and "Yesterday".
  // Call reload() to fill the model.
  JournalModel(core::AccountRepository* accounts,
               core::CategoryRepository* categories,
               core::CurrencyRepository* currencies,
               core::OperationRepository* operations,
               core::PersonRepository* persons, core::LabelRepository* labels,
               TodayFunction today, QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static JournalModel* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  // Without a default argument (Google style); call rowCount({}).
  [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index,
                              int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

  [[nodiscard]] int year() const;
  [[nodiscard]] int month() const;
  [[nodiscard]] QString monthTitle() const;
  [[nodiscard]] qint64 accountId() const { return account_id_; }
  void setAccountId(qint64 account_id);
  [[nodiscard]] QString accountName() const;
  [[nodiscard]] qint64 personId() const { return person_id_; }
  void setPersonId(qint64 person_id);
  [[nodiscard]] QString personName() const;
  [[nodiscard]] qint64 categoryId() const { return category_id_; }
  void setCategoryId(qint64 category_id);
  [[nodiscard]] QString categoryName() const;
  [[nodiscard]] qint64 labelId() const { return label_id_; }
  void setLabelId(qint64 label_id);
  [[nodiscard]] QString labelName() const;
  [[nodiscard]] QString commentText() const { return comment_text_; }
  void setCommentText(const QString& text);
  [[nodiscard]] bool searching() const {
    return !comment_text_.trimmed().isEmpty();
  }
  [[nodiscard]] bool truncated() const { return truncated_; }
  // A Q_PROPERTY getter must be a member function, so it cannot be static.
  // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
  [[nodiscard]] int searchLimit() const { return kSearchLimit; }
  [[nodiscard]] QVariantList accountChoices() const { return account_choices_; }
  [[nodiscard]] QVariantList categoryChoices() const {
    return category_choices_;
  }
  [[nodiscard]] QVariantList personChoices() const { return person_choices_; }
  [[nodiscard]] QVariantList labelChoices() const { return label_choices_; }
  // Empty unless the last reload() failed.
  [[nodiscard]] QString errorText() const { return error_text_; }

  // The month (1..12) with only these filters (-1: none); the Report tab's
  // link to a category's operations (ADR-0025).
  Q_INVOKABLE void showMonth(int year, int month, qint64 account_id,
                             qint64 category_id, qint64 label_id);
  Q_INVOKABLE void previousMonth();
  Q_INVOKABLE void nextMonth();
  // Reads the operations again (after an operation, account or category
  // changed) and the names behind them.
  Q_INVOKABLE void reload();

 signals:
  void loaded();

 private:
  struct Row {
    core::OperationId id;
    QString day_text;
    QString title;
    QString account;
    QString amount_text;
    QString kind;
    QString comment;
    QString refund_note;
    bool over_refunded = false;
    QString shares_note;
    QString labels;
  };

  // The day header: "Today", "Yesterday" or e.g. "Fri, 23 Oct" (with the
  // year when it is not the current one).
  [[nodiscard]] QString DayText(std::chrono::year_month_day date) const;
  // The query for the current month or search, with the filters.
  [[nodiscard]] core::OperationFilter Filter() const;
  // The rows of `operations`; `refunded` holds the refunded total of each
  // expense that has refunds.
  [[nodiscard]] std::vector<Row> MakeRows(
      const std::vector<core::Operation>& operations,
      const std::map<core::AccountId, AccountInfo>& accounts,
      const std::map<core::CategoryId, QString>& categories,
      const std::map<core::LabelId, QString>& labels,
      const std::map<core::OperationId, std::int64_t>& refunded) const;

  core::AccountRepository* accounts_;
  core::CategoryRepository* categories_;
  core::CurrencyRepository* currencies_;
  core::OperationRepository* operations_;
  core::PersonRepository* persons_;
  core::LabelRepository* labels_;
  TodayFunction today_;

  std::chrono::year_month month_;  // the month shown
  qint64 account_id_ = -1;
  qint64 person_id_ = -1;
  qint64 category_id_ = -1;
  qint64 label_id_ = -1;
  QString comment_text_;
  bool truncated_ = false;
  std::vector<Row> rows_;
  QVariantList account_choices_;
  QVariantList category_choices_;
  QVariantList person_choices_;
  QVariantList label_choices_;
  QString error_text_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_MODELS_JOURNAL_MODEL_H_
