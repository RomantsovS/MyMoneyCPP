#ifndef MYMONEY_UI_MODELS_FILTER_TEXTS_H_
#define MYMONEY_UI_MODELS_FILTER_TEXTS_H_

#include <chrono>
#include <vector>

#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtGlobal>

#include "core/category.h"
#include "core/label.h"

namespace mymoney::ui {

// Texts the Journal and Report tabs share: their filter pickers' choices and
// the month title.

// A picker's choice: {id, name}.
[[nodiscard]] QVariantMap Choice(qint64 id, const QString& name);

// The name of the choice `id` in `choices`, without the indent of a group's
// category; empty if there is none.
[[nodiscard]] QString ChoiceName(const QVariantList& choices, qint64 id);

// `any` (-1), then the expense and the income tree like the Categories page:
// root categories, then each group followed by its categories (indented).
[[nodiscard]] QVariantList CategoryChoices(
    const std::vector<core::Category>& all, const QString& any);

// `any` (-1), then every label - also archived ones; by name.
[[nodiscard]] QVariantList LabelChoices(const std::vector<core::Label>& labels,
                                        const QString& any);

// "Октябрь 2026": the standalone month name, capitalized (Russian names are
// lower case).
[[nodiscard]] QString MonthTitle(std::chrono::year_month month);

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_MODELS_FILTER_TEXTS_H_
