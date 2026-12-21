#include "importer/catalogue_import.h"

#include <expected>
#include <optional>
#include <ranges>
#include <set>
#include <utility>

#include "core/account.h"
#include "core/category.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/label.h"
#include "core/person.h"
#include "importer/catalogue_plan.h"

namespace mymoney::importer {
namespace {

// The importer's amounts have two decimals (OneCAmount).
constexpr int kMinorDigits = 2;

core::Status AddMissingCurrencies(const CataloguePlan& plan,
                                  core::CurrencyRepository& currencies) {
  std::set<core::CurrencyCode> codes;
  for (const core::CurrencyCode code : plan.currencies | std::views::values) {
    codes.insert(code);
  }
  for (const core::CurrencyCode code : codes) {
    const core::Result<core::Currency> existing = currencies.Get(code);
    if (existing) {
      continue;
    }
    if (existing.error().code != core::ErrorCode::kNotFound) {
      return std::unexpected(existing.error());
    }
    if (core::Status added = core::Currency::Create(code, kMinorDigits)
                                 .and_then([&](const core::Currency& currency) {
                                   return currencies.Add(currency);
                                 });
        !added) {
      return added;
    }
  }
  return {};
}

core::Status WriteAccounts(const CataloguePlan& plan,
                           core::AccountService& accounts,
                           ImportedCatalogues& imported) {
  for (const PlannedAccount& planned : plan.accounts) {
    core::Result<core::Account> account = accounts.Create({
        .name = planned.name,
        .currency = planned.currency,
        .allow_negative = false,
    });
    if (!account) {
      return std::unexpected(std::move(account).error());
    }
    if (planned.archive) {
      imported.to_archive.push_back(account->id);
    }
    imported.accounts.emplace(planned.wallet, std::move(*account));
  }
  return {};
}

core::Status WriteCategories(const CataloguePlan& plan,
                             core::CategoryService& categories,
                             ImportedCatalogues& imported) {
  for (const PlannedCategory& planned : plan.categories) {
    std::optional<core::CategoryId> parent;
    if (planned.group.has_value()) {
      parent = imported.categories.at(*planned.group);
    }
    const core::Result<core::Category> category = categories.Create({
        .name = planned.name,
        .kind = planned.kind,
        .parent_id = parent,
        .is_group = planned.is_group,
    });
    if (!category) {
      return std::unexpected(category.error());
    }
    imported.categories.push_back(category->id);
  }
  return {};
}

core::Status WriteNamed(const CataloguePlan& plan,
                        const CatalogueServices& services,
                        ImportedCatalogues& imported) {
  for (const PlannedNamedItem& planned : plan.people) {
    const core::Result<core::Person> person =
        services.people->Create(planned.name);
    if (!person) {
      return std::unexpected(person.error());
    }
    imported.people.emplace(planned.ref, person->id);
  }
  for (const PlannedNamedItem& planned : plan.labels) {
    const core::Result<core::Label> label =
        services.labels->Create(planned.name);
    if (!label) {
      return std::unexpected(label.error());
    }
    imported.labels.emplace(planned.ref, label->id);
  }
  return {};
}

}  // namespace

core::Result<ImportedCatalogues> WriteCatalogues(
    const CataloguePlan& plan, const CatalogueServices& services) {
  ImportedCatalogues imported{
      .currencies = plan.currencies,
      .accounts = {},
      .categories = {},
      .people = {},
      .labels = {},
      .to_archive = {},
  };
  core::Status status =
      AddMissingCurrencies(plan, *services.currencies)
          .and_then(
              [&] { return WriteAccounts(plan, *services.accounts, imported); })
          .and_then([&] {
            return WriteCategories(plan, *services.categories, imported);
          })
          .and_then([&] { return WriteNamed(plan, services, imported); });
  if (!status) {
    return std::unexpected(std::move(status).error());
  }
  return imported;
}

}  // namespace mymoney::importer
