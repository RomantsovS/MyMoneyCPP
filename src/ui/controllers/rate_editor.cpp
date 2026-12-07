#include "ui/controllers/rate_editor.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QJSEngine>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QUtf8StringView>
#include <QVariantList>
#include <QVariantMap>

#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/rate_feed.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "core/services/rate_service.h"
#include "ui/rate_text.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {
namespace {

QString CodeText(core::CurrencyCode code) {
  return QUtf8StringView(code.code()).toString();
}

QVariantMap HistoryRow(const core::ExchangeRate& rate) {
  const QString text = QString::fromStdString(core::DescribeRate(rate));
  return {
      {QStringLiteral("dateText"), FormatRateDate(rate.date())},
      {QStringLiteral("rateText"), text},
      {QStringLiteral("originText"), RateOriginName(rate.origin())},
  };
}

}  // namespace

RateEditor::RateEditor(core::CurrencyRepository* currencies,
                       core::ExchangeRateRepository* rates,
                       core::RateService* service, Today today, QObject* parent)
    : QObject(parent),
      currencies_(currencies),
      rates_(rates),
      service_(service),
      today_(std::move(today)) {
  core::Check(currencies_ != nullptr && rates_ != nullptr &&
                  service_ != nullptr && today_,
              "RateEditor needs its repositories, RateService and a clock");
}

RateEditor* RateEditor::create(QQmlEngine* qml_engine,
                               QJSEngine* /*js_engine*/) {
  return SingletonInstance<RateEditor>::ForEngine(qml_engine);
}

QString RateEditor::code() const {
  return code_.has_value() ? CodeText(*code_) : QString();
}

bool RateEditor::root() const { return code_ == core::kRootCurrency; }

void RateEditor::setRateSource(int source) {
  if (!code_.has_value() || source < 0 ||
      source > static_cast<int>(core::RateSource::kOff) ||
      source == rateSource()) {
    return;
  }
  const auto new_source = static_cast<core::RateSource>(source);
  if (const core::Status status = service_->SetRateSource(*code_, new_source);
      !status) {
    error_text_ = QString::fromStdString(status.error().message);
    emit changed();
    return;
  }
  rate_source_ = new_source;
  error_text_.clear();
  emit changed();
  emit saved();
}

// NOLINTNEXTLINE(readability-convert-member-functions-to-static): a property
QStringList RateEditor::rateSourceNames() const { return RateSourceNames(); }

void RateEditor::setQuote(const QString& quote) { SetField(quote_, quote); }

void RateEditor::setUnits(const QString& units) { SetField(units_, units); }

void RateEditor::setValue(const QString& value) { SetField(value_, value); }

void RateEditor::SetField(QString& field, const QString& value) {
  if (value != field) {
    field = value;
    emit changed();
  }
}

bool RateEditor::valid() const {
  return code_.has_value() && !quote_.isEmpty() &&
         !units_.trimmed().isEmpty() && !value_.trimmed().isEmpty();
}

void RateEditor::open(const QString& code) {
  error_text_.clear();
  const core::Status status =
      core::CurrencyCode::Parse(code.toStdString())
          .and_then([&](core::CurrencyCode parsed) { return Load(parsed); });
  if (!status) {
    code_.reset();
    error_text_ = QString::fromStdString(status.error().message);
  }
  emit changed();
}

bool RateEditor::addRate() {
  if (!code_.has_value()) {
    return false;
  }
  const core::Status status =
      ManualRate()
          .and_then([&](const core::ExchangeRate::Fields& fields) {
            return service_->SetManualRate(fields);
          })
          .and_then(
              [&](const core::ExchangeRate& /*rate*/) { return Load(*code_); });
  if (!status) {
    error_text_ = QString::fromStdString(status.error().message);
    emit changed();
    return false;
  }
  error_text_.clear();
  emit changed();
  emit saved();
  return true;
}

core::Status RateEditor::Load(core::CurrencyCode code) {
  const core::Result<core::Currency> currency = currencies_->Get(code);
  if (!currency) {
    return std::unexpected(currency.error());
  }
  const core::Result<std::vector<core::ExchangeRate>> rates =
      rates_->List(code);
  if (!rates) {
    return std::unexpected(rates.error());
  }
  const core::Result<std::vector<core::Currency>> all = currencies_->List();
  if (!all) {
    return std::unexpected(all.error());
  }

  code_ = code;
  rate_source_ = currency->rate_source();
  history_.clear();
  const std::size_t shown =
      std::min(rates->size(), static_cast<std::size_t>(kHistoryLength));
  for (std::size_t i = 0; i < shown; ++i) {
    history_.append(HistoryRow(rates->at(i)));
  }
  quote_choices_.clear();
  for (const core::Currency& other : *all) {
    if (other.code() != code) {
      quote_choices_.append(CodeText(other.code()));
    }
  }
  value_.clear();
  units_ = QStringLiteral("1");
  if (!rates->empty()) {
    const core::ExchangeRate& latest = rates->front();
    quote_ = CodeText(latest.quote());
    if (latest.base() == core::RateBase::kCurrency) {
      units_ = QString::number(latest.units());
    }
  } else if (const QString root = CodeText(core::kRootCurrency);
             quote_choices_.contains(root)) {
    quote_ = root;
  } else {
    quote_ = quote_choices_.isEmpty() ? QString() : quote_choices_.front();
  }
  return {};
}

core::Result<core::ExchangeRate::Fields> RateEditor::ManualRate() const {
  bool units_ok = false;
  const qlonglong units = units_.trimmed().toLongLong(&units_ok);
  if (!units_ok || units <= 0) {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        tr("The units must be a positive whole number.").toStdString());
  }
  const std::string text = value_.trimmed().toStdString();
  const std::optional<std::int64_t> value =
      core::ParseRateValue(text, text.contains(',') ? ',' : '.');
  if (!value.has_value() || *value == 0) {
    return core::MakeError(
        core::ErrorCode::kInvalidArgument,
        tr("Enter the rate as a positive number with at most 8 decimals.")
            .toStdString());
  }
  return core::CurrencyCode::Parse(quote_.toStdString())
      .transform([&](core::CurrencyCode quote) {
        return core::ExchangeRate::Fields{
            .currency = *code_,
            .quote = quote,
            .date = today_(),
            .base = core::RateBase::kCurrency,
            .units = units,
            .value = *value,
            .origin = core::RateOrigin::kManual,
        };
      });
}

}  // namespace mymoney::ui
