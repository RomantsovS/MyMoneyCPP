#include "ui/models/report_model.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QDate>
#include <QHash>
#include <QJSEngine>
#include <QLocale>
#include <QModelIndex>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QtGlobal>

#include "core/account.h"
#include "core/category.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/services/report_service.h"
#include "core/strong_id.h"
#include "ui/date_convert.h"
#include "ui/models/filter_texts.h"
#include "ui/money_format.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {
namespace {

// "Any account", then your own accounts - also archived ones.
QVariantList AccountChoices(const std::vector<core::Account>& accounts) {
  QVariantList choices{Choice(-1, ReportModel::tr("Any account"))};
  for (const core::Account& account : accounts) {
    choices.append(
        Choice(account.id.value(), QString::fromStdString(account.name)));
  }
  return choices;
}

// -1 if `id` is not among `choices` any more (deleted): it filters nothing.
qint64 KnownOrAny(const QVariantList& choices, qint64 id) {
  return id >= 0 && ChoiceName(choices, id).isEmpty() ? -1 : id;
}

// "1 Jan – 15 Mar 2026"; the year on both sides when they differ.
QString RangeTitle(std::chrono::year_month_day from,
                   std::chrono::year_month_day to) {
  const QLocale locale;
  const QString with_year = QStringLiteral("d MMM yyyy");
  return QStringLiteral("%1 – %2").arg(
      locale.toString(ToQDate(from), from.year() == to.year()
                                         ? QStringLiteral("d MMM")
                                         : with_year),
      locale.toString(ToQDate(to), with_year));
}

// [year, month 1..12, day] for QML.
QVariantList DateParts(QDate date) {
  return {date.year(), date.month(), date.day()};
}

// The month of today's date - the first month the report shows.
std::chrono::year_month CurrentMonth(const ReportModel::TodayFunction& today) {
  core::Check(today != nullptr, "ReportModel needs today");
  const std::chrono::year_month_day date = today();
  return date.year() / date.month();
}

}  // namespace

ReportModel::ReportModel(core::AccountRepository* accounts,
                         core::CategoryRepository* categories,
                         core::CurrencyRepository* currencies,
                         core::LabelRepository* labels,
                         core::ReportService* reports,
                         const TodayFunction& today, QObject* parent)
    : QAbstractListModel(parent),
      accounts_(accounts),
      categories_(categories),
      currencies_repo_(currencies),
      labels_(labels),
      reports_(reports),
      month_(CurrentMonth(today)) {
  core::Check(accounts_ != nullptr && categories_ != nullptr &&
                  currencies_repo_ != nullptr && labels_ != nullptr &&
                  reports_ != nullptr,
              "ReportModel needs its repositories and the report service");
}

ReportModel* ReportModel::create(QQmlEngine* qml_engine,
                                 QJSEngine* /*js_engine*/) {
  return SingletonInstance<ReportModel>::ForEngine(qml_engine);
}

int ReportModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant ReportModel::data(const QModelIndex& index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row& row = rows_.at(static_cast<std::size_t>(index.row()));
  switch (role) {
    case kSectionRole:
      return row.section;
    case kDepthRole:
      return row.depth;
    case kIsGroupRole:
      return row.is_group;
    case kCategoryIdRole:
      return QVariant::fromValue(row.category_id);
    case Qt::DisplayRole:
    case kNameRole:
      return row.name;
    case kAmountTextRole:
      return row.amount_text;
    default:
      return {};
  }
}

QHash<int, QByteArray> ReportModel::roleNames() const {
  return {
      {kSectionRole, "section"}, {kDepthRole, "depth"},
      {kIsGroupRole, "isGroup"}, {kCategoryIdRole, "categoryId"},
      {kNameRole, "name"},       {kAmountTextRole, "amountText"},
  };
}

void ReportModel::setYearMode(bool year_mode) {
  if (year_mode != year_mode_) {
    year_mode_ = year_mode;
    reload();
  }
}

QString ReportModel::periodTitle() const {
  if (range_.has_value()) {
    return RangeTitle(range_->from, range_->to);
  }
  if (year_mode_) {
    return QString::number(static_cast<int>(month_.year()));
  }
  return MonthTitle(month_);
}

QDate ReportModel::fromDate() const { return ToQDate(Period().from); }

QDate ReportModel::toDate() const { return ToQDate(Period().to); }

QString ReportModel::fromText() const {
  return QLocale().toString(fromDate(), QLocale::ShortFormat);
}

QString ReportModel::toText() const {
  return QLocale().toString(toDate(), QLocale::ShortFormat);
}

QVariantList ReportModel::fromParts() const { return DateParts(fromDate()); }

QVariantList ReportModel::toParts() const { return DateParts(toDate()); }

int ReportModel::year() const { return static_cast<int>(month_.year()); }

int ReportModel::month() const {
  return static_cast<int>(static_cast<unsigned>(month_.month()));
}

void ReportModel::setCurrency(const QString& code) {
  if (code != chosen_currency_) {
    chosen_currency_ = code;
    reload();
  }
}

void ReportModel::setDisplayCurrency(const QString& code) {
  if (code != display_currency_) {
    display_currency_ = code;
    reload();
  }
}

void ReportModel::setAccountId(qint64 account_id) {
  if (account_id != account_id_) {
    account_id_ = account_id;
    reload();
  }
}

QString ReportModel::accountName() const {
  return ChoiceName(account_choices_, account_id_);
}

void ReportModel::setCategoryId(qint64 category_id) {
  if (category_id != category_id_) {
    category_id_ = category_id;
    reload();
  }
}

QString ReportModel::categoryName() const {
  return ChoiceName(category_choices_, category_id_);
}

void ReportModel::setLabelId(qint64 label_id) {
  if (label_id != label_id_) {
    label_id_ = label_id;
    reload();
  }
}

QString ReportModel::labelName() const {
  return ChoiceName(label_choices_, label_id_);
}

void ReportModel::previous() {
  if (year_mode_) {
    month_ -= std::chrono::years{1};
  } else {
    month_ -= std::chrono::months{1};
  }
  reload();
}

void ReportModel::next() {
  if (year_mode_) {
    month_ += std::chrono::years{1};
  } else {
    month_ += std::chrono::months{1};
  }
  reload();
}

void ReportModel::setRange(QDate from, QDate to) {
  if (!from.isValid() || !to.isValid()) {
    return;
  }
  if (from > to) {
    std::swap(from, to);
  }
  range_ = Range{.from = FromQDate(from), .to = FromQDate(to)};
  reload();
}

void ReportModel::setRangeFrom(int year, int month, int day) {
  setRange(QDate(year, month, day), toDate());
}

void ReportModel::setRangeTo(int year, int month, int day) {
  setRange(fromDate(), QDate(year, month, day));
}

void ReportModel::clearRange() {
  if (range_.has_value()) {
    range_.reset();
    reload();
  }
}

ReportModel::Range ReportModel::Period() const {
  if (range_.has_value()) {
    return *range_;
  }
  if (year_mode_) {
    return {
        .from = month_.year() / std::chrono::January / 1,
        .to = month_.year() / std::chrono::December / 31,
    };
  }
  return {
      .from = month_ / std::chrono::day{1},
      .to = std::chrono::year_month_day{month_ / std::chrono::last},
  };
}

core::OperationFilter ReportModel::Filter() const {
  const Range period = Period();
  core::OperationFilter filter{.from = period.from, .to = period.to};
  if (account_id_ >= 0) {
    filter.account_id = core::AccountId(account_id_);
  }
  if (category_id_ >= 0) {
    filter.category_id = core::CategoryId(category_id_);
  }
  if (label_id_ >= 0) {
    filter.label_id = core::LabelId(label_id_);
  }
  return filter;
}

std::optional<std::size_t> ReportModel::ShownReport(
    const std::vector<core::CurrencyReport>& reports) const {
  if (reports.empty()) {
    return std::nullopt;
  }
  for (const QString& wanted : {chosen_currency_, display_currency_}) {
    const auto found =
        std::ranges::find_if(reports, [&](const core::CurrencyReport& report) {
          return QString::fromUtf8(report.currency.code()) == wanted;
        });
    if (found != reports.end()) {
      return static_cast<std::size_t>(std::distance(reports.begin(), found));
    }
  }
  return 0;
}

void ReportModel::AppendSection(const QString& section, const QString& title,
                                const core::ReportSection& part, int digits,
                                std::vector<Row>& rows) {
  if (part.rows.empty()) {
    return;
  }
  const auto amount = [&](const core::Money& money) {
    return FormatMinorUnits(money.minor_units(), digits);
  };
  rows.push_back({
      .section = section,
      .depth = 0,
      .is_group = false,
      .category_id = -1,
      .name = title,
      .amount_text = amount(part.total),
  });
  for (const core::ReportRow& row : part.rows) {
    rows.push_back({
        .section = section,
        .depth = 1,
        .is_group = row.category.is_group,
        .category_id = row.category.id.value(),
        .name = QString::fromStdString(row.category.name),
        .amount_text = amount(row.amount),
    });
    for (const core::CategoryAmount& line : row.categories) {
      rows.push_back({
          .section = section,
          .depth = 2,
          .is_group = false,
          .category_id = line.category.id.value(),
          .name = QString::fromStdString(line.category.name),
          .amount_text = amount(line.amount),
      });
    }
  }
}

void ReportModel::reload() {
  std::vector<Row> rows;
  QStringList currencies;
  QString currency;
  QString net_text;
  int net_sign = 0;

  // The names for the filter pickers, then the report.
  const core::Status status =
      labels_->List()
          .and_then([&](const std::vector<core::Label>& labels) {
            label_choices_ = LabelChoices(labels, tr("Any label"));
            label_id_ = KnownOrAny(label_choices_, label_id_);
            return accounts_->List();
          })
          .and_then([&](const std::vector<core::Account>& accounts) {
            account_choices_ = AccountChoices(accounts);
            account_id_ = KnownOrAny(account_choices_, account_id_);
            return categories_->List();
          })
          .and_then([&](const std::vector<core::Category>& categories) {
            category_choices_ = CategoryChoices(categories, tr("Any category"));
            category_id_ = KnownOrAny(category_choices_, category_id_);
            return reports_->Build(Filter());
          })
          .and_then([&](const std::vector<core::CurrencyReport>& reports)
                        -> core::Status {
            for (const core::CurrencyReport& report : reports) {
              currencies.append(QString::fromUtf8(report.currency.code()));
            }
            const std::optional<std::size_t> shown = ShownReport(reports);
            if (!shown.has_value()) {
              return {};
            }
            const core::CurrencyReport& report = reports.at(*shown);
            currency = currencies.at(static_cast<qsizetype>(*shown));
            return currencies_repo_->Get(report.currency)
                .transform([&](const core::Currency& found) {
                  const int digits = found.minor_digits();
                  AppendSection(QStringLiteral("expenses"), tr("Expenses"),
                                report.expenses, digits, rows);
                  AppendSection(QStringLiteral("income"), tr("Income"),
                                report.income, digits, rows);
                  if (report.net.IsPositive()) {
                    net_sign = 1;
                  } else if (report.net.IsNegative()) {
                    net_sign = -1;
                  }
                  net_text = FormatMoney(report.net, digits);
                  if (net_sign > 0) {
                    net_text.prepend(QLocale().positiveSign());
                  }
                });
          });

  beginResetModel();
  if (status) {
    rows_ = std::move(rows);
    error_text_.clear();
  } else {
    rows_.clear();
    currencies.clear();
    currency.clear();
    net_text.clear();
    net_sign = 0;
    error_text_ = QString::fromStdString(status.error().message);
  }
  endResetModel();
  currencies_list_ = std::move(currencies);
  currency_ = std::move(currency);
  net_text_ = std::move(net_text);
  net_sign_ = net_sign;
  emit loaded();
}

}  // namespace mymoney::ui
