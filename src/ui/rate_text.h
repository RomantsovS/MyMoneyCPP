#ifndef MYMONEY_UI_RATE_TEXT_H_
#define MYMONEY_UI_RATE_TEXT_H_

#include <chrono>

#include <QString>
#include <QStringList>

#include "core/currency.h"
#include "core/exchange_rate.h"

namespace mymoney::ui {

// Texts about exchange rates shared by the Currencies pages (ADR-0020).

// "Auto", "ECB", "CBR", "Manual", "Off".
[[nodiscard]] QString RateSourceName(core::RateSource source);
// Every rate source's name, in the enum's order: a ComboBox index is the
// source's value.
[[nodiscard]] QStringList RateSourceNames();
// Where a stored rate came from: "ECB", "CBR", "manual".
[[nodiscard]] QString RateOriginName(core::RateOrigin origin);
// A rate's date in the default locale: "7 Dec 2026".
[[nodiscard]] QString FormatRateDate(std::chrono::year_month_day date);

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_RATE_TEXT_H_
