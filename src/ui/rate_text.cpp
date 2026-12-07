#include "ui/rate_text.h"

#include <chrono>

#include <QCoreApplication>
#include <QLocale>
#include <QString>
#include <QStringList>

#include "core/currency.h"
#include "core/exchange_rate.h"
#include "ui/date_convert.h"

namespace mymoney::ui {

QString RateSourceName(core::RateSource source) {
  switch (source) {
    case core::RateSource::kAuto:
      return QCoreApplication::translate("RateText", "Auto");
    case core::RateSource::kEcb:
      return QCoreApplication::translate("RateText", "ECB");
    case core::RateSource::kCbr:
      return QCoreApplication::translate("RateText", "CBR");
    case core::RateSource::kManual:
      return QCoreApplication::translate("RateText", "Manual");
    case core::RateSource::kOff:
      return QCoreApplication::translate("RateText", "Off");
  }
  return {};
}

QStringList RateSourceNames() {
  return {
      RateSourceName(core::RateSource::kAuto),
      RateSourceName(core::RateSource::kEcb),
      RateSourceName(core::RateSource::kCbr),
      RateSourceName(core::RateSource::kManual),
      RateSourceName(core::RateSource::kOff),
  };
}

QString RateOriginName(core::RateOrigin origin) {
  switch (origin) {
    case core::RateOrigin::kEcb:
      return QCoreApplication::translate("RateText", "ECB");
    case core::RateOrigin::kCbr:
      return QCoreApplication::translate("RateText", "CBR");
    case core::RateOrigin::kManual:
      return QCoreApplication::translate("RateText", "manual");
  }
  return {};
}

QString FormatRateDate(std::chrono::year_month_day date) {
  return QLocale().toString(ToQDate(date), QStringLiteral("d MMM yyyy"));
}

}  // namespace mymoney::ui
