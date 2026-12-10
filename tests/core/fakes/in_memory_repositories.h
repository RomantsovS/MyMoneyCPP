#ifndef MYMONEY_TESTS_CORE_FAKES_IN_MEMORY_REPOSITORIES_H_
#define MYMONEY_TESTS_CORE_FAKES_IN_MEMORY_REPOSITORIES_H_

// Hand-written fakes of the repository interfaces (ADR-0012): they really
// store data, in memory, so tests can check the resulting state. The SQLite
// repositories of M2 must behave the same way.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/account.h"
#include "core/category.h"
#include "core/check.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/label.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/exchange_rate_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/repositories/setting_repository.h"
#include "core/strong_id.h"

namespace mymoney::core::test {

class InMemoryCurrencyRepository final : public CurrencyRepository {
 public:
  Status Add(const Currency& currency) override {
    if (currencies_.contains(currency.code())) {
      return MakeError(
          ErrorCode::kRuleViolation,
          std::format("currency {} already exists", currency.code().code()));
    }
    currencies_.emplace(currency.code(), currency);
    return {};
  }

  Result<Currency> Get(CurrencyCode code) override {
    const auto it = currencies_.find(code);
    if (it == currencies_.end()) {
      return MakeError(ErrorCode::kNotFound,
                       std::format("unknown currency {}", code.code()));
    }
    return it->second;
  }

  Result<std::vector<Currency>> List() override {
    std::vector<Currency> result;
    for (const auto& [code, currency] : currencies_) {
      result.push_back(currency);
    }
    return result;
  }

  Status SetRateSource(CurrencyCode code, RateSource source) override {
    const Result<Currency> currency = Get(code);
    if (!currency) {
      return std::unexpected(currency.error());
    }
    currencies_.insert_or_assign(
        code, Currency::Create(code, currency->minor_digits(), source).value());
    return {};
  }

 private:
  std::map<CurrencyCode, Currency> currencies_;
};

// One rate per currency and day, like the primary key of the exchange_rate
// table: Put replaces. Both currencies must be known, like its foreign keys.
class InMemoryExchangeRateRepository final : public ExchangeRateRepository {
 public:
  explicit InMemoryExchangeRateRepository(CurrencyRepository* currencies)
      : currencies_(currencies) {}

  Status Put(const ExchangeRate& rate) override {
    if (!currencies_->Get(rate.currency()).has_value() ||
        !currencies_->Get(rate.quote()).has_value()) {
      return MakeError(ErrorCode::kStorage, "FOREIGN KEY constraint failed");
    }
    rates_.insert_or_assign(Key{rate.currency(), rate.date()}, rate);
    return {};
  }

  Result<std::vector<ExchangeRate>> List(CurrencyCode currency) override {
    std::vector<ExchangeRate> result;
    for (const auto& [key, rate] : rates_ | std::views::reverse) {
      if (key.first == currency) {
        result.push_back(rate);
      }
    }
    return result;
  }

  Result<std::optional<ExchangeRate>> GetLatest(
      CurrencyCode currency, std::chrono::year_month_day on) override {
    // The first key after (currency, on), then one step back.
    auto it = rates_.upper_bound(Key{currency, on});
    if (it == rates_.begin()) {
      return std::nullopt;
    }
    --it;
    if (it->first.first != currency) {
      return std::nullopt;
    }
    return it->second;
  }

 private:
  using Key = std::pair<CurrencyCode, std::chrono::year_month_day>;
  CurrencyRepository* currencies_;
  std::map<Key, ExchangeRate> rates_;
};

class InMemorySettingRepository final : public SettingRepository {
 public:
  Result<std::optional<std::string>> Get(std::string_view key) override {
    const auto it = settings_.find(key);
    if (it == settings_.end()) {
      return std::nullopt;
    }
    return it->second;
  }

  Status Set(std::string_view key, std::string_view value) override {
    settings_.insert_or_assign(std::string(key), std::string(value));
    return {};
  }

 private:
  std::map<std::string, std::string, std::less<>> settings_;
};

class InMemoryAccountRepository final : public AccountRepository {
 public:
  Result<Account> Add(const NewAccount& account) override {
    // Like the UNIQUE index in SQLite (migration 0002): a storage error.
    if (GetByName(account.name).has_value()) {
      return MakeError(ErrorCode::kStorage,
                       "UNIQUE constraint failed: account.name");
    }
    const AccountId id(next_id_++);
    const Account stored{
        .id = id,
        .name = account.name,
        .currency = account.currency,
        .archived = false,
        .allow_negative = account.allow_negative,
        .person_id = std::nullopt,
    };
    accounts_.emplace(id, stored);
    return stored;
  }

  // Like the unique index account_of_person (migration 0007). The person and
  // the currency are not checked, as the currency of Add() is not.
  Result<Account> AddDebtAccount(PersonId person_id,
                                 CurrencyCode currency) override {
    if (GetDebtAccount(person_id, currency).has_value()) {
      return MakeError(
          ErrorCode::kStorage,
          "UNIQUE constraint failed: account.person_id, account.currency");
    }
    const AccountId id(next_id_++);
    const Account stored{
        .id = id,
        .name = "",
        .currency = currency,
        .archived = false,
        .allow_negative = true,
        .person_id = person_id,
    };
    accounts_.emplace(id, stored);
    return stored;
  }

  Result<Account> GetDebtAccount(PersonId person_id,
                                 CurrencyCode currency) override {
    for (const auto& [id, account] : accounts_) {
      if (account.person_id == person_id && account.currency == currency) {
        return account;
      }
    }
    return MakeError(ErrorCode::kNotFound,
                     std::format("person {} has no account in {}",
                                 person_id.value(), currency.code()));
  }

  Result<std::vector<Account>> ListDebtAccounts() override {
    std::vector<Account> result;
    for (const auto& [id, account] : accounts_) {
      if (account.is_debt()) {
        result.push_back(account);
      }
    }
    return result;
  }

  Result<Account> Get(AccountId id) override {
    const auto it = accounts_.find(id);
    if (it == accounts_.end()) {
      return NotFound(id);
    }
    return it->second;
  }

  Result<Account> GetByName(std::string_view name) override {
    for (const auto& [id, account] : accounts_) {
      // A debt account's name is NULL in SQLite: it never matches.
      if (!account.is_debt() && account.name == name) {
        return account;
      }
    }
    return MakeError(ErrorCode::kNotFound,
                     std::format("no account named '{}'", name));
  }

  Result<std::vector<Account>> List() override {
    std::vector<Account> result;
    for (const auto& [id, account] : accounts_) {
      if (!account.is_debt()) {
        result.push_back(account);
      }
    }
    return result;
  }

  Status SetArchived(AccountId id, bool archived) override {
    const auto it = accounts_.find(id);
    if (it == accounts_.end()) {
      return NotFound(id);
    }
    it->second.archived = archived;
    return {};
  }

  Status SetAllowNegative(AccountId id, bool allow_negative) override {
    const auto it = accounts_.find(id);
    if (it == accounts_.end()) {
      return NotFound(id);
    }
    it->second.allow_negative = allow_negative;
    return {};
  }

  Status Rename(AccountId id, std::string_view name) override {
    const auto it = accounts_.find(id);
    if (it == accounts_.end()) {
      return NotFound(id);
    }
    // Like the UNIQUE index in SQLite (migration 0002): a storage error.
    if (const Result<Account> other = GetByName(name);
        other.has_value() && other->id != id) {
      return MakeError(ErrorCode::kStorage,
                       "UNIQUE constraint failed: account.name");
    }
    it->second.name = std::string(name);
    return {};
  }

 private:
  static std::unexpected<Error> NotFound(AccountId id) {
    return MakeError(ErrorCode::kNotFound,
                     std::format("no account with id {}", id.value()));
  }

  std::int64_t next_id_ = 1;
  std::map<AccountId, Account> accounts_;
};

// Names are unique, like person_name_unique; archiving a person archives
// their debt accounts, like the trigger person_archived (migration 0007).
class InMemoryPersonRepository final : public PersonRepository {
 public:
  explicit InMemoryPersonRepository(AccountRepository* accounts)
      : accounts_(accounts) {}

  Result<Person> Add(std::string_view name) override {
    if (GetByName(name).has_value()) {
      return MakeError(ErrorCode::kStorage,
                       "UNIQUE constraint failed: person.name");
    }
    const PersonId id(next_id_++);
    const Person stored{.id = id, .name = std::string(name), .archived = false};
    persons_.emplace(id, stored);
    return stored;
  }

  Result<Person> Get(PersonId id) override {
    const auto it = persons_.find(id);
    if (it == persons_.end()) {
      return NotFound(id);
    }
    return it->second;
  }

  Result<Person> GetByName(std::string_view name) override {
    for (const auto& [id, person] : persons_) {
      if (person.name == name) {
        return person;
      }
    }
    return MakeError(ErrorCode::kNotFound,
                     std::format("no person named '{}'", name));
  }

  Result<std::vector<Person>> List() override {
    std::vector<Person> result;
    for (const auto& [id, person] : persons_) {
      result.push_back(person);
    }
    return result;
  }

  Status Rename(PersonId id, std::string_view name) override {
    const auto it = persons_.find(id);
    if (it == persons_.end()) {
      return NotFound(id);
    }
    if (const Result<Person> other = GetByName(name);
        other.has_value() && other->id != id) {
      return MakeError(ErrorCode::kStorage,
                       "UNIQUE constraint failed: person.name");
    }
    it->second.name = std::string(name);
    return {};
  }

  Status SetArchived(PersonId id, bool archived) override {
    const auto it = persons_.find(id);
    if (it == persons_.end()) {
      return NotFound(id);
    }
    it->second.archived = archived;
    const Result<std::vector<Account>> debts = accounts_->ListDebtAccounts();
    if (!debts) {
      return std::unexpected(debts.error());
    }
    for (const Account& account : *debts) {
      if (account.person_id == id) {
        if (Status status = accounts_->SetArchived(account.id, archived);
            !status) {
          return status;
        }
      }
    }
    return {};
  }

 private:
  static std::unexpected<Error> NotFound(PersonId id) {
    return MakeError(ErrorCode::kNotFound,
                     std::format("no person with id {}", id.value()));
  }

  AccountRepository* accounts_;
  std::int64_t next_id_ = 1;
  std::map<PersonId, Person> persons_;
};

class InMemoryCategoryRepository final : public CategoryRepository {
 public:
  Result<Category> Add(const NewCategory& category) override {
    // Like the UNIQUE index in SQLite (migration 0002): a storage error.
    if (GetByName(category.name).has_value()) {
      return MakeError(ErrorCode::kStorage,
                       "UNIQUE constraint failed: category.name");
    }
    // Like the triggers of migration 0003 (ADR-0015).
    if (category.parent_id.has_value()) {
      if (category.is_group) {
        return MakeError(ErrorCode::kStorage, "a group must be at the root");
      }
      const auto parent = categories_.find(*category.parent_id);
      if (parent == categories_.end() || !parent->second.is_group ||
          parent->second.kind != category.kind) {
        return MakeError(
            ErrorCode::kStorage,
            "a category can only be inside a group of the same kind");
      }
    }
    const CategoryId id(next_id_++);
    const Category stored{.id = id,
                          .name = category.name,
                          .kind = category.kind,
                          .parent_id = category.parent_id,
                          .is_group = category.is_group};
    categories_.emplace(id, stored);
    return stored;
  }

  Result<Category> Get(CategoryId id) override {
    const auto it = categories_.find(id);
    if (it == categories_.end()) {
      return MakeError(ErrorCode::kNotFound,
                       std::format("no category with id {}", id.value()));
    }
    return it->second;
  }

  Result<Category> GetByName(std::string_view name) override {
    for (const auto& [id, category] : categories_) {
      if (category.name == name) {
        return category;
      }
    }
    return MakeError(ErrorCode::kNotFound,
                     std::format("no category named '{}'", name));
  }

  Result<std::vector<Category>> List() override {
    std::vector<Category> result;
    for (const auto& [id, category] : categories_) {
      result.push_back(category);
    }
    return result;
  }

  Status Rename(CategoryId id, std::string_view name) override {
    const auto it = categories_.find(id);
    if (it == categories_.end()) {
      return MakeError(ErrorCode::kNotFound,
                       std::format("no category with id {}", id.value()));
    }
    // Like the UNIQUE index in SQLite (migration 0002): a storage error.
    if (const Result<Category> other = GetByName(name);
        other.has_value() && other->id != id) {
      return MakeError(ErrorCode::kStorage,
                       "UNIQUE constraint failed: category.name");
    }
    it->second.name = std::string(name);
    return {};
  }

  [[nodiscard]] std::size_t size() const { return categories_.size(); }

 private:
  std::int64_t next_id_ = 1;
  std::map<CategoryId, Category> categories_;
};

class InMemoryOperationRepository final : public OperationRepository {
 public:
  // Like the database, the fake knows the categories: it refuses movements on
  // groups. It knows the accounts for the person filter, and the labels for
  // their foreign key. None is owned; all must outlive the fake.
  InMemoryOperationRepository(InMemoryCategoryRepository* categories,
                              InMemoryAccountRepository* accounts,
                              LabelRepository* labels)
      : categories_(categories), accounts_(accounts), labels_(labels) {}

  Result<Operation> Add(const OperationDraft& draft) override {
    if (Status status =
            CheckNoGroups(draft)
                .and_then([&] { return CheckRefundOfExists(draft); })
                .and_then([&] { return CheckLabelsExist(draft); });
        !status) {
      return std::unexpected(std::move(status).error());
    }
    Operation stored{.id = OperationId(next_id_++), .draft = draft};
    operations_.push_back(stored);
    return stored;
  }

  Result<Operation> Replace(OperationId id,
                            const OperationDraft& draft) override {
    const auto it = std::ranges::find(operations_, id, &Operation::id);
    if (it == operations_.end()) {
      return MakeError(ErrorCode::kNotFound,
                       std::format("no operation with id {}", id.value()));
    }
    // All or nothing, like the transaction in SQLite: the old one stays.
    if (Status status =
            CheckNoGroups(draft)
                .and_then([&] { return CheckRefundOfExists(draft); })
                .and_then([&] { return CheckLabelsExist(draft); });
        !status) {
      return std::unexpected(std::move(status).error());
    }
    it->draft = draft;
    if (draft.type() == OperationType::kExpense) {
      FollowCategory(id, *draft.movements().front().category_id);
    }
    return *it;
  }

  Status Delete(OperationId id) override {
    const auto it = std::ranges::find(operations_, id, &Operation::id);
    if (it == operations_.end()) {
      return MakeError(ErrorCode::kNotFound,
                       std::format("no operation with id {}", id.value()));
    }
    // Like the foreign key refund_of (migration 0006).
    if (std::ranges::any_of(operations_, [&](const Operation& operation) {
          return operation.draft.refund_of() == id;
        })) {
      return MakeError(ErrorCode::kStorage, "FOREIGN KEY constraint failed");
    }
    operations_.erase(it);
    return {};
  }

  Result<Operation> Get(OperationId id) override {
    const auto it = std::ranges::find(operations_, id, &Operation::id);
    if (it == operations_.end()) {
      return MakeError(ErrorCode::kNotFound,
                       std::format("no operation with id {}", id.value()));
    }
    return *it;
  }

  Result<std::vector<Operation>> List(const OperationFilter& filter) override {
    std::vector<Operation> result;
    for (const Operation& operation : operations_) {
      const OperationDraft& draft = operation.draft;
      if ((filter.from && draft.date() < *filter.from) ||
          (filter.to && draft.date() > *filter.to)) {
        continue;
      }
      if (filter.account_id &&
          std::ranges::none_of(draft.movements(), [&](const Movement& m) {
            return m.account_id == *filter.account_id;
          })) {
        continue;
      }
      if (filter.category_id &&
          std::ranges::none_of(draft.movements(), [&](const Movement& m) {
            return InCategory(m.category_id, *filter.category_id);
          })) {
        continue;
      }
      if (filter.comment_contains &&
          AsciiLower(draft.comment())
                  .find(AsciiLower(*filter.comment_contains)) ==
              std::string::npos) {
        continue;
      }
      if (filter.refund_of && draft.refund_of() != filter.refund_of) {
        continue;
      }
      if (filter.person_id &&
          std::ranges::none_of(draft.movements(), [&](const Movement& m) {
            const Result<Account> account = accounts_->Get(m.account_id);
            return account && account->person_id == filter.person_id;
          })) {
        continue;
      }
      if (filter.label_id &&
          !std::ranges::contains(draft.labels(), *filter.label_id)) {
        continue;
      }
      result.push_back(operation);
    }
    // Stored in id order; a stable sort by date keeps that order per day.
    std::ranges::stable_sort(result, {}, [](const Operation& operation) {
      return operation.draft.date();
    });
    if (filter.order == OperationOrder::kNewestFirst) {
      std::ranges::reverse(result);
    }
    if (filter.limit.has_value() &&
        std::cmp_less(*filter.limit, result.size())) {
      // erase, not resize: an Operation has no default value (ADR-0012).
      result.erase(result.begin() + *filter.limit, result.end());
    }
    return result;
  }

  Result<Operation> Latest(OperationType type) override {
    // Stored in id order: the last match is the most recently entered.
    const auto it = std::ranges::find(
        operations_ | std::views::reverse, type,
        [](const Operation& operation) { return operation.draft.type(); });
    if (it == std::ranges::end(operations_ | std::views::reverse)) {
      return MakeError(ErrorCode::kNotFound, "no such operation yet");
    }
    return *it;
  }

  Result<std::vector<CategoryId>> RecentCategories(OperationType type,
                                                   int limit) override {
    std::vector<CategoryId> result;
    for (const Operation& operation : operations_ | std::views::reverse) {
      if (std::cmp_greater_equal(result.size(), limit)) {
        break;
      }
      if (operation.draft.type() != type) {
        continue;
      }
      for (const Movement& movement : operation.draft.movements()) {
        if (movement.category_id.has_value() &&
            std::ranges::find(result, *movement.category_id) == result.end()) {
          result.push_back(*movement.category_id);
        }
      }
    }
    return result;
  }

  Result<std::vector<LabelId>> RecentLabels(int limit) override {
    Check(limit >= 0, "RecentLabels needs a limit >= 0");
    std::vector<LabelId> result;
    // Newest first; an operation's labels are sorted by id.
    for (const Operation& operation : operations_ | std::views::reverse) {
      for (const LabelId id : operation.draft.labels()) {
        if (std::cmp_greater_equal(result.size(), limit)) {
          return result;
        }
        const Result<Label> label = labels_->Get(id);
        if (label.has_value() && !label->archived &&
            !std::ranges::contains(result, id)) {
          result.push_back(id);
        }
      }
    }
    return result;
  }

  Result<std::int64_t> SumMovements(
      AccountId account_id,
      std::optional<std::chrono::year_month_day> up_to) override {
    std::int64_t sum = 0;
    for (const Operation& operation : operations_) {
      if (up_to.has_value() && operation.draft.date() > *up_to) {
        continue;
      }
      for (const Movement& movement : operation.draft.movements()) {
        if (movement.account_id == account_id) {
          sum += movement.amount.minor_units();
        }
      }
    }
    return sum;
  }

  Result<LowestBalance> FindLowestBalance(
      AccountId account_id, std::chrono::year_month_day from,
      std::optional<std::chrono::year_month_day> before) override {
    Check(!before.has_value() || *before > from,
          "FindLowestBalance needs before > from");
    // The daily totals after `from`, in date order.
    std::map<std::chrono::year_month_day, std::int64_t> totals;
    for (const Operation& operation : operations_) {
      const std::chrono::year_month_day date = operation.draft.date();
      if (date <= from || (before.has_value() && date >= *before)) {
        continue;
      }
      for (const Movement& movement : operation.draft.movements()) {
        if (movement.account_id == account_id) {
          totals[date] += movement.amount.minor_units();
        }
      }
    }
    std::int64_t balance = SumMovements(account_id, from).value();
    LowestBalance lowest{.date = from, .minor_units = balance};
    for (const auto& [date, total] : totals) {
      balance += total;
      if (balance < lowest.minor_units) {
        lowest = {.date = date, .minor_units = balance};
      }
    }
    return lowest;
  }

  Result<std::vector<RefundedTotal>> SumRefunds(
      const std::vector<OperationId>& expense_ids) override {
    std::map<OperationId, std::int64_t> totals;  // ordered by id
    for (const Operation& operation : operations_) {
      const std::optional<OperationId> expense = operation.draft.refund_of();
      if (expense.has_value() && std::ranges::contains(expense_ids, *expense)) {
        totals[*expense] +=
            operation.draft.movements().front().amount.minor_units();
      }
    }
    std::vector<RefundedTotal> result;
    for (const auto& [expense_id, minor_units] : totals) {
      result.push_back({.expense_id = expense_id, .minor_units = minor_units});
    }
    return result;
  }

  Result<std::vector<CategorySum>> SumByCategory(
      const OperationFilter& filter) override {
    // The operations List() would return, in any order.
    OperationFilter all = filter;
    all.limit = std::nullopt;
    const Result<std::vector<Operation>> operations = List(all);
    if (!operations) {
      return std::unexpected(operations.error());
    }
    // Ordered by category id, then currency code, like the SQL.
    std::map<std::pair<CategoryId, CurrencyCode>, std::int64_t> totals;
    for (const Operation& operation : *operations) {
      for (const Movement& movement : operation.draft.movements()) {
        if (movement.category_id.has_value()) {
          totals[{*movement.category_id, movement.amount.currency()}] +=
              movement.amount.minor_units();
        }
      }
    }
    std::vector<CategorySum> result;
    for (const auto& [key, minor_units] : totals) {
      result.push_back({.category_id = key.first,
                        .currency = key.second,
                        .minor_units = minor_units});
    }
    return result;
  }

  // Fake-only: how many operations are stored.
  [[nodiscard]] std::size_t size() const { return operations_.size(); }

 private:
  // Like the trigger of migration 0003 (ADR-0015).
  Status CheckNoGroups(const OperationDraft& draft) {
    for (const Movement& movement : draft.movements()) {
      if (movement.category_id.has_value()) {
        const Result<Category> category =
            categories_->Get(*movement.category_id);
        if (category.has_value() && category->is_group) {
          return MakeError(ErrorCode::kStorage,
                           "a group cannot have operations");
        }
      }
    }
    return {};
  }

  // Like the foreign key refund_of (migration 0006).
  Status CheckRefundOfExists(const OperationDraft& draft) {
    const std::optional<OperationId> original = draft.refund_of();
    if (original.has_value() &&
        std::ranges::find(operations_, *original, &Operation::id) ==
            operations_.end()) {
      return MakeError(ErrorCode::kStorage, "FOREIGN KEY constraint failed");
    }
    return {};
  }

  // Like the foreign key operation_label.label_id (migration 0008).
  Status CheckLabelsExist(const OperationDraft& draft) {
    for (const LabelId label : draft.labels()) {
      if (!labels_->Get(label).has_value()) {
        return MakeError(ErrorCode::kStorage, "FOREIGN KEY constraint failed");
      }
    }
    return {};
  }

  // The refunds of expense `id` get its category (ADR-0022).
  void FollowCategory(OperationId id, CategoryId category_id) {
    for (Operation& operation : operations_) {
      const OperationDraft& refund = operation.draft;
      if (refund.refund_of() != id) {
        continue;
      }
      const Movement& back = refund.movements().front();
      OperationDraft moved =
          OperationDraft::Refund(refund.date(), back.account_id, category_id,
                                 back.amount, refund.comment(), id)
              .value();
      moved.SetLabels(refund.labels());
      operation.draft = std::move(moved);
    }
  }

  // The movement's category is `wanted`, or `wanted` is its group.
  bool InCategory(std::optional<CategoryId> category_id, CategoryId wanted) {
    if (!category_id.has_value()) {
      return false;
    }
    if (*category_id == wanted) {
      return true;
    }
    const Result<Category> category = categories_->Get(*category_id);
    return category.has_value() && category->parent_id == wanted;
  }

  // Like SQLite's LIKE, which ignores case for Latin letters only.
  static std::string AsciiLower(std::string text) {
    for (char& c : text) {
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
    }
    return text;
  }

  InMemoryCategoryRepository* categories_;
  InMemoryAccountRepository* accounts_;
  LabelRepository* labels_;
  std::int64_t next_id_ = 1;
  std::vector<Operation> operations_;
};

class InMemoryLabelRepository final : public LabelRepository {
 public:
  // Which operations have a label is stored with the operations, so the fake
  // asks them, like the database's foreign key does. Not owned; must outlive
  // the fake.
  explicit InMemoryLabelRepository(OperationRepository* operations)
      : operations_(operations) {}

  Result<Label> Add(std::string_view name) override {
    if (GetByName(name).has_value()) {
      return MakeError(ErrorCode::kStorage,
                       "UNIQUE constraint failed: label.name");
    }
    const LabelId id(next_id_++);
    const Label stored{.id = id, .name = std::string(name), .archived = false};
    labels_.emplace(id, stored);
    return stored;
  }

  Result<Label> Get(LabelId id) override {
    const auto it = labels_.find(id);
    if (it == labels_.end()) {
      return NotFound(id);
    }
    return it->second;
  }

  Result<Label> GetByName(std::string_view name) override {
    for (const auto& [id, label] : labels_) {
      if (label.name == name) {
        return label;
      }
    }
    return MakeError(ErrorCode::kNotFound,
                     std::format("no label named '{}'", name));
  }

  Result<std::vector<Label>> List() override {
    std::vector<Label> result;
    for (const auto& [id, label] : labels_) {
      result.push_back(label);
    }
    // Like ORDER BY name: byte by byte.
    std::ranges::sort(result, {}, &Label::name);
    return result;
  }

  Status Rename(LabelId id, std::string_view name) override {
    const auto it = labels_.find(id);
    if (it == labels_.end()) {
      return NotFound(id);
    }
    if (const Result<Label> other = GetByName(name);
        other.has_value() && other->id != id) {
      return MakeError(ErrorCode::kStorage,
                       "UNIQUE constraint failed: label.name");
    }
    it->second.name = std::string(name);
    return {};
  }

  Status SetArchived(LabelId id, bool archived) override {
    const auto it = labels_.find(id);
    if (it == labels_.end()) {
      return NotFound(id);
    }
    it->second.archived = archived;
    return {};
  }

  Status Delete(LabelId id) override {
    const auto it = labels_.find(id);
    if (it == labels_.end()) {
      return NotFound(id);
    }
    const Result<std::int64_t> used = CountOperations(id);
    if (!used) {
      return std::unexpected(used.error());
    }
    // Like ON DELETE RESTRICT (migration 0008).
    if (*used > 0) {
      return MakeError(ErrorCode::kStorage, "FOREIGN KEY constraint failed");
    }
    labels_.erase(it);
    return {};
  }

  Result<std::int64_t> CountOperations(LabelId id) override {
    return operations_->List({}).transform(
        [&](const std::vector<Operation>& operations) {
          return static_cast<std::int64_t>(std::ranges::count_if(
              operations, [&](const Operation& operation) {
                return std::ranges::contains(operation.draft.labels(), id);
              }));
        });
  }

 private:
  static std::unexpected<Error> NotFound(LabelId id) {
    return MakeError(ErrorCode::kNotFound,
                     std::format("no label with id {}", id.value()));
  }

  OperationRepository* operations_;
  std::int64_t next_id_ = 1;
  std::map<LabelId, Label> labels_;
};

}  // namespace mymoney::core::test

#endif  // MYMONEY_TESTS_CORE_FAKES_IN_MEMORY_REPOSITORIES_H_
