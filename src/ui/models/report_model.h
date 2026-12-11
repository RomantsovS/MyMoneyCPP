#ifndef MYMONEY_UI_MODELS_REPORT_MODEL_H_
#define MYMONEY_UI_MODELS_REPORT_MODEL_H_

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QDate>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QtGlobal>
#include <QtQmlIntegration>

#include "core/currency_code.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/services/report_service.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The Report tab (ADR-0025): income and expenses by category for a month, a
// year or a custom range, one currency at a time. The rows are flat: each
// section's header with its total, then its rows - groups and categories
// without a group - and a group's categories indented below it. The net is a
// property. Filters: an own account, a category or group, a label.
class ReportModel : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  // A year at a time instead of a month; ‹ › move by a year.
  Q_PROPERTY(bool yearMode READ yearMode WRITE setYearMode NOTIFY loaded FINAL)
  // "Октябрь 2026", "2026" or, with a range, "1 Jan – 15 Mar 2026".
  Q_PROPERTY(QString periodTitle READ periodTitle NOTIFY loaded FINAL)
  // A custom range is set: ‹ › and the month/year switch do not apply.
  Q_PROPERTY(bool rangeSet READ rangeSet NOTIFY loaded FINAL)
  // The range, or the period shown: for the filter dialog's buttons as text
  // ("10/1/26"), for its calendars as [year, month 1..12, day] - numbers,
  // never a JavaScript Date (a time in a time zone).
  Q_PROPERTY(QString fromText READ fromText NOTIFY loaded FINAL)
  Q_PROPERTY(QString toText READ toText NOTIFY loaded FINAL)
  Q_PROPERTY(QVariantList fromParts READ fromParts NOTIFY loaded FINAL)
  Q_PROPERTY(QVariantList toParts READ toParts NOTIFY loaded FINAL)
  // The month shown (also in year mode: the year's month the switch goes
  // back to); for the journal link.
  Q_PROPERTY(int year READ year NOTIFY loaded FINAL)
  Q_PROPERTY(int month READ month NOTIFY loaded FINAL)  // 1..12
  // A tap on a row opens the journal: only for a month, no range.
  Q_PROPERTY(bool canOpenJournal READ canOpenJournal NOTIFY loaded FINAL)
  // The currencies with sums in the period, by code; the one shown.
  Q_PROPERTY(QStringList currencies READ currencies NOTIFY loaded FINAL)
  Q_PROPERTY(
      QString currency READ currency WRITE setCurrency NOTIFY loaded FINAL)
  // The Accounts page's display currency (ADR-0020), the first choice.
  Q_PROPERTY(QString displayCurrency READ displayCurrency WRITE
                 setDisplayCurrency NOTIFY loaded FINAL)
  // Income minus expenses, with its sign and currency: "+1 865,00 EUR".
  Q_PROPERTY(QString netText READ netText NOTIFY loaded FINAL)
  // -1, 0 or 1: the net's colour.
  Q_PROPERTY(int netSign READ netSign NOTIFY loaded FINAL)
  // -1: any account / category / label.
  Q_PROPERTY(
      qint64 accountId READ accountId WRITE setAccountId NOTIFY loaded FINAL)
  Q_PROPERTY(QString accountName READ accountName NOTIFY loaded FINAL)
  Q_PROPERTY(
      qint64 categoryId READ categoryId WRITE setCategoryId NOTIFY loaded FINAL)
  Q_PROPERTY(QString categoryName READ categoryName NOTIFY loaded FINAL)
  Q_PROPERTY(qint64 labelId READ labelId WRITE setLabelId NOTIFY loaded FINAL)
  Q_PROPERTY(QString labelName READ labelName NOTIFY loaded FINAL)
  // For the filter pickers: maps {id, name}, starting with "any" (-1). Own
  // accounts only (also archived ones); categories include groups.
  Q_PROPERTY(
      QVariantList accountChoices READ accountChoices NOTIFY loaded FINAL)
  Q_PROPERTY(
      QVariantList categoryChoices READ categoryChoices NOTIFY loaded FINAL)
  Q_PROPERTY(QVariantList labelChoices READ labelChoices NOTIFY loaded FINAL)
  Q_PROPERTY(QString errorText READ errorText NOTIFY loaded FINAL)

 public:
  // The roles QML reads, by name (see roleNames()). Qt passes roles as int.
  static constexpr int kSectionRole = Qt::UserRole + 1;  // expenses/income
  // 0: the section's header, 1: a group or a category without a group,
  // 2: a group's category.
  static constexpr int kDepthRole = Qt::UserRole + 2;
  static constexpr int kIsGroupRole = Qt::UserRole + 3;
  static constexpr int kCategoryIdRole = Qt::UserRole + 4;  // -1: header
  static constexpr int kNameRole = Qt::UserRole + 5;
  static constexpr int kAmountTextRole = Qt::UserRole + 6;  // no currency

  using TodayFunction = std::function<std::chrono::year_month_day()>;

  // Not owned; must outlive the model. `today` gives the first month shown.
  // Call reload() to fill the model.
  ReportModel(core::AccountRepository* accounts,
              core::CategoryRepository* categories,
              core::CurrencyRepository* currencies,
              core::LabelRepository* labels, core::ReportService* reports,
              const TodayFunction& today, QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static ReportModel* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  // Without a default argument (Google style); call rowCount({}).
  [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index,
                              int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

  [[nodiscard]] bool yearMode() const { return year_mode_; }
  void setYearMode(bool year_mode);
  [[nodiscard]] QString periodTitle() const;
  [[nodiscard]] bool rangeSet() const { return range_.has_value(); }
  [[nodiscard]] QDate fromDate() const;
  [[nodiscard]] QDate toDate() const;
  [[nodiscard]] QString fromText() const;
  [[nodiscard]] QString toText() const;
  [[nodiscard]] QVariantList fromParts() const;
  [[nodiscard]] QVariantList toParts() const;
  [[nodiscard]] int year() const;
  [[nodiscard]] int month() const;
  [[nodiscard]] bool canOpenJournal() const {
    return !year_mode_ && !range_.has_value();
  }
  [[nodiscard]] QStringList currencies() const { return currencies_list_; }
  [[nodiscard]] QString currency() const { return currency_; }
  // The user's choice; kept while the app runs, also for periods that do
  // not have it.
  void setCurrency(const QString& code);
  [[nodiscard]] QString displayCurrency() const { return display_currency_; }
  void setDisplayCurrency(const QString& code);
  [[nodiscard]] QString netText() const { return net_text_; }
  [[nodiscard]] int netSign() const { return net_sign_; }
  [[nodiscard]] qint64 accountId() const { return account_id_; }
  void setAccountId(qint64 account_id);
  [[nodiscard]] QString accountName() const;
  [[nodiscard]] qint64 categoryId() const { return category_id_; }
  void setCategoryId(qint64 category_id);
  [[nodiscard]] QString categoryName() const;
  [[nodiscard]] qint64 labelId() const { return label_id_; }
  void setLabelId(qint64 label_id);
  [[nodiscard]] QString labelName() const;
  [[nodiscard]] QVariantList accountChoices() const { return account_choices_; }
  [[nodiscard]] QVariantList categoryChoices() const {
    return category_choices_;
  }
  [[nodiscard]] QVariantList labelChoices() const { return label_choices_; }
  // Empty unless the last reload() failed.
  [[nodiscard]] QString errorText() const { return error_text_; }

  // A month or a year back or forward.
  Q_INVOKABLE void previous();
  Q_INVOKABLE void next();
  // A custom range (both days included); `from` after `to` swaps them.
  void setRange(QDate from, QDate to);
  // One end of the range (month 1..12); the other is the period's.
  Q_INVOKABLE void setRangeFrom(int year, int month, int day);
  Q_INVOKABLE void setRangeTo(int year, int month, int day);
  Q_INVOKABLE void clearRange();
  // Builds the report again (after an operation, account, category or label
  // changed) and the names behind it.
  Q_INVOKABLE void reload();

 signals:
  void loaded();

 private:
  struct Row {
    QString section;
    int depth = 0;
    bool is_group = false;
    qint64 category_id = -1;
    QString name;
    QString amount_text;
  };

  // Appends the header and rows of a non-empty section; amounts with
  // `digits` decimals.
  static void AppendSection(const QString& section, const QString& title,
                            const core::ReportSection& part, int digits,
                            std::vector<Row>& rows);
  struct Range {
    std::chrono::year_month_day from;
    std::chrono::year_month_day to;
  };

  // The days the report covers: the range, the year or the month.
  [[nodiscard]] Range Period() const;
  [[nodiscard]] core::OperationFilter Filter() const;
  // The currency shown among `reports`: the user's choice, the display
  // currency, or the first by code.
  [[nodiscard]] std::optional<std::size_t> ShownReport(
      const std::vector<core::CurrencyReport>& reports) const;

  core::AccountRepository* accounts_;
  core::CategoryRepository* categories_;
  core::CurrencyRepository* currencies_repo_;
  core::LabelRepository* labels_;
  core::ReportService* reports_;

  std::chrono::year_month month_;  // the month shown, or the year's month
  bool year_mode_ = false;
  std::optional<Range> range_;
  QString chosen_currency_;   // set by the user; may be absent
  QString display_currency_;  // from the Accounts page
  QString currency_;          // shown
  QStringList currencies_list_;
  QString net_text_;
  int net_sign_ = 0;
  qint64 account_id_ = -1;
  qint64 category_id_ = -1;
  qint64 label_id_ = -1;
  std::vector<Row> rows_;
  QVariantList account_choices_;
  QVariantList category_choices_;
  QVariantList label_choices_;
  QString error_text_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_MODELS_REPORT_MODEL_H_
