// Contract tests (ADR-0013): the SAME tests run against the in-memory fakes and
// the SQLite repositories. If the two ever behave differently, a test fails -
// so the fast M1 service tests on fakes stay meaningful for the real app.

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/fakes/in_memory_repositories.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/strong_id.h"
#include "core/test_util.h"
#include "storage/sqlite/database.h"
#include "storage/sqlite_account_repository.h"
#include "storage/sqlite_category_repository.h"
#include "storage/sqlite_currency_repository.h"
#include "storage/sqlite_exchange_rate_repository.h"
#include "storage/sqlite_label_repository.h"
#include "storage/sqlite_operation_repository.h"
#include "storage/sqlite_person_repository.h"
#include "storage/sqlite_setting_repository.h"
#include "storage/storage.h"

namespace mymoney::core::test {
namespace {

// The two implementations under test, with the same member names.
struct InMemoryRepositories {
  InMemoryCurrencyRepository currencies;
  InMemoryAccountRepository accounts;
  InMemoryCategoryRepository categories;
  // Point to each other; only the later member's address is taken early.
  InMemoryOperationRepository operations{&categories, &accounts, &labels};
  InMemoryLabelRepository labels{&operations};
  InMemoryPersonRepository persons{&accounts};
  InMemoryExchangeRateRepository rates{&currencies};
  InMemorySettingRepository settings;
};

struct SqliteRepositories {
  // Declared first: the repositories below point to it.
  storage::sqlite::Database db = storage::OpenStorage(":memory:").value();
  storage::SqliteCurrencyRepository currencies{&db};
  storage::SqliteAccountRepository accounts{&db};
  storage::SqliteCategoryRepository categories{&db};
  storage::SqliteOperationRepository operations{&db};
  storage::SqlitePersonRepository persons{&db};
  storage::SqliteLabelRepository labels{&db};
  storage::SqliteExchangeRateRepository rates{&db};
  storage::SqliteSettingRepository settings{&db};
};

template <typename Repositories>
class RepositoryContractTest : public ::testing::Test {
 protected:
  RepositoryContractTest() {
    repos_.currencies.Add(Currency::Create(kEur, 2).value()).value();
    repos_.currencies.Add(Currency::Create(kUsd, 2).value()).value();
  }

  Account AddAccount(std::string_view name, CurrencyCode currency = kEur) {
    return repos_.accounts
        .Add({.name = std::string(name), .currency = currency})
        .value();
  }

  Person AddPerson(std::string_view name) {
    return repos_.persons.Add(name).value();
  }

  Label AddLabel(std::string_view name) {
    return repos_.labels.Add(name).value();
  }

  Category AddCategory(std::string_view name, CategoryKind kind,
                       std::optional<CategoryId> group_id = std::nullopt) {
    return repos_.categories
        .Add({.name = std::string(name), .kind = kind, .parent_id = group_id})
        .value();
  }

  Category AddGroup(std::string_view name, CategoryKind kind) {
    return repos_.categories
        .Add({.name = std::string(name),
              .kind = kind,
              .parent_id = std::nullopt,
              .is_group = true})
        .value();
  }

  // The card's end-of-day balances: 1 Oct 10.00, 3 Oct 1.00 (-15.00 and
  // +6.00 that day), 10 Oct -2.00, 12 Oct 3.00, 20 Oct -2.00.
  Account AddCardWithUpsAndDowns() {
    const Account card = AddAccount("Card EUR");
    const Account cash = AddAccount("Cash EUR");
    const Category food = AddCategory("Food", CategoryKind::kExpense);
    const Category salary = AddCategory("Salary", CategoryKind::kIncome);
    const auto add = [&](const Result<OperationDraft>& draft) {
      EXPECT_TRUE(repos_.operations.Add(draft.value()).has_value());
    };
    add(OperationDraft::Income(Date(2026, 10, 1), card.id, salary.id, Eur(1000),
                               ""));
    add(OperationDraft::Expense(Date(2026, 10, 3), card.id, food.id, Eur(1500),
                                ""));
    add(OperationDraft::Income(Date(2026, 10, 3), card.id, salary.id, Eur(600),
                               ""));
    add(OperationDraft::Transfer(Date(2026, 10, 10), card.id, Eur(300), cash.id,
                                 Eur(300), ""));
    add(OperationDraft::Income(Date(2026, 10, 12), card.id, salary.id, Eur(500),
                               ""));
    add(OperationDraft::Expense(Date(2026, 10, 20), card.id, food.id, Eur(500),
                                ""));
    // Another account's movements do not count.
    add(OperationDraft::Expense(Date(2026, 10, 11), cash.id, food.id, Eur(9000),
                                ""));
    return card;
  }

  // For the report sums (ADR-0025): expenses in Food > Groceries (30 Nov
  // 1.00, 1 Dec 2.00 with Trip), Food > Cafe (2 Dec 4.00 from Cash, Trip)
  // and Rent (3 Dec 8.00), all on Card unless said otherwise.
  struct FilterExamples {
    Account card;
    Account cash;
    Category food;
    Category groceries;
    Category cafe;
    Category rent;
    Label trip;
  };

  FilterExamples AddFilterExamples() {
    const Category food = AddGroup("Food", CategoryKind::kExpense);
    FilterExamples examples{
        .card = AddAccount("Card"),
        .cash = AddAccount("Cash"),
        .food = food,
        .groceries = AddCategory("Groceries", CategoryKind::kExpense, food.id),
        .cafe = AddCategory("Cafe", CategoryKind::kExpense, food.id),
        .rent = AddCategory("Rent", CategoryKind::kExpense),
        .trip = AddLabel("Trip"),
    };
    const auto add = [&](const Result<OperationDraft>& draft,
                         std::vector<LabelId> labels) {
      OperationDraft labelled = draft.value();
      labelled.SetLabels(std::move(labels));
      EXPECT_TRUE(repos_.operations.Add(labelled).has_value());
    };
    add(OperationDraft::Expense(Date(2026, 11, 30), examples.card.id,
                                examples.groceries.id, Eur(100), ""),
        {});
    add(OperationDraft::Expense(Date(2026, 12, 1), examples.card.id,
                                examples.groceries.id, Eur(200), ""),
        {examples.trip.id});
    add(OperationDraft::Expense(Date(2026, 12, 2), examples.cash.id,
                                examples.cafe.id, Eur(400), ""),
        {examples.trip.id});
    add(OperationDraft::Expense(Date(2026, 12, 3), examples.card.id,
                                examples.rent.id, Eur(800), ""),
        {});
    return examples;
  }

  Repositories repos_;
};

// A report row in EUR.
CategorySum EurSum(CategoryId id, std::int64_t minor_units) {
  return {.category_id = id, .currency = kEur, .minor_units = minor_units};
}

// Readable test names: RepositoryContractTest/InMemory.*, .../Sqlite.*
class ImplementationNames {
 public:
  template <typename T>
  static std::string GetName(int /*index*/) {
    return std::is_same_v<T, InMemoryRepositories> ? "InMemory" : "Sqlite";
  }
};

using Implementations =
    ::testing::Types<InMemoryRepositories, SqliteRepositories>;
TYPED_TEST_SUITE(RepositoryContractTest, Implementations, ImplementationNames);

// --- Currencies
// ---------------------------------------------------------------

TYPED_TEST(RepositoryContractTest, GetsStoredCurrency) {
  const Result<Currency> eur = this->repos_.currencies.Get(kEur);

  ASSERT_TRUE(eur.has_value()) << eur.error().message;
  EXPECT_EQ(eur->code(), kEur);
  EXPECT_EQ(eur->minor_digits(), 2);
}

TYPED_TEST(RepositoryContractTest, UnknownCurrencyIsNotFound) {
  const Result<Currency> jpy = this->repos_.currencies.Get(CurrencyCode("JPY"));

  ASSERT_FALSE(jpy.has_value());
  EXPECT_EQ(jpy.error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, AddingAnExistingCurrencyIsARuleViolation) {
  const Status status =
      this->repos_.currencies.Add(Currency::Create(kEur, 2).value());

  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code, ErrorCode::kRuleViolation);
}

TYPED_TEST(RepositoryContractTest, ListsCurrenciesByCode) {
  const Result<std::vector<Currency>> list = this->repos_.currencies.List();

  ASSERT_TRUE(list.has_value()) << list.error().message;
  ASSERT_EQ(list->size(), 2U);
  EXPECT_EQ(list->front().code(), kEur);
  EXPECT_EQ(list->back().code(), kUsd);
}

TYPED_TEST(RepositoryContractTest, StoresCodesOfFiveLetters) {
  const CurrencyCode usdt("USDT");
  ASSERT_TRUE(this->repos_.currencies.Add(Currency::Create(usdt, 2).value()));

  EXPECT_EQ(this->repos_.currencies.Get(usdt)->code().code(), "USDT");
  // Sorted as text: USD < USDT.
  const Result<std::vector<Currency>> list = this->repos_.currencies.List();
  ASSERT_TRUE(list.has_value()) << list.error().message;
  ASSERT_EQ(list->size(), 3U);
  EXPECT_EQ(list->back().code(), usdt);
}

TYPED_TEST(RepositoryContractTest, StoresAndChangesTheRateSource) {
  const CurrencyCode kzt("KZT");
  ASSERT_TRUE(this->repos_.currencies.Add(
      Currency::Create(kzt, 2, RateSource::kCbr).value()));
  EXPECT_EQ(this->repos_.currencies.Get(kEur)->rate_source(),
            RateSource::kAuto);
  EXPECT_EQ(this->repos_.currencies.Get(kzt)->rate_source(), RateSource::kCbr);

  for (const RateSource source : {
           RateSource::kAuto,
           RateSource::kEcb,
           RateSource::kCbr,
           RateSource::kManual,
           RateSource::kOff,
       }) {
    ASSERT_TRUE(this->repos_.currencies.SetRateSource(kzt, source));
    const Result<Currency> stored = this->repos_.currencies.Get(kzt);
    ASSERT_TRUE(stored.has_value()) << stored.error().message;
    EXPECT_EQ(stored->rate_source(), source);
    EXPECT_EQ(stored->minor_digits(), 2);
  }
}

TYPED_TEST(RepositoryContractTest, RateSourceOfUnknownCurrencyIsNotFound) {
  const Status status = this->repos_.currencies.SetRateSource(
      CurrencyCode("JPY"), RateSource::kManual);

  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code, ErrorCode::kNotFound);
}

// --- Accounts
// -----------------------------------------------------------------

TYPED_TEST(RepositoryContractTest, StoresAccountsWithDistinctIds) {
  const Account cash = this->AddAccount("Cash EUR");
  const Account card = this->AddAccount("Card USD Bank1", kUsd);

  EXPECT_NE(cash.id, card.id);
  EXPECT_EQ(this->repos_.accounts.Get(cash.id), cash);
  EXPECT_EQ(this->repos_.accounts.Get(card.id), card);
  EXPECT_EQ(card.currency, kUsd);
  EXPECT_FALSE(card.archived);
}

TYPED_TEST(RepositoryContractTest, FindsAccountByExactName) {
  const Account card = this->AddAccount("Card USD Bank1", kUsd);

  EXPECT_EQ(this->repos_.accounts.GetByName("Card USD Bank1"), card);
  const Result<Account> other =
      this->repos_.accounts.GetByName("card usd bank1");
  ASSERT_FALSE(other.has_value());
  EXPECT_EQ(other.error().code, ErrorCode::kNotFound);
}

// The UNIQUE index of migration 0002; the fake mirrors it. (Services report
// duplicates earlier and more clearly, as kRuleViolation.)
TYPED_TEST(RepositoryContractTest, StorageRejectsDuplicateNames) {
  this->AddAccount("Cash EUR");
  this->AddCategory("Food", CategoryKind::kExpense);

  const Result<Account> account =
      this->repos_.accounts.Add({.name = "Cash EUR", .currency = kUsd});
  const Result<Category> category =
      this->repos_.categories.Add({.name = "Food",
                                   .kind = CategoryKind::kIncome,
                                   .parent_id = std::nullopt});

  ASSERT_FALSE(account.has_value());
  EXPECT_EQ(account.error().code, ErrorCode::kStorage);
  ASSERT_FALSE(category.has_value());
  EXPECT_EQ(category.error().code, ErrorCode::kStorage);
}

TYPED_TEST(RepositoryContractTest, UnknownAccountIsNotFound) {
  const Result<Account> account = this->repos_.accounts.Get(AccountId(999));

  ASSERT_FALSE(account.has_value());
  EXPECT_EQ(account.error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, ListsAccountsInCreationOrder) {
  const Account first = this->AddAccount("First");
  const Account second = this->AddAccount("Second");

  EXPECT_EQ(this->repos_.accounts.List(),
            (std::vector<Account>{first, second}));
}

TYPED_TEST(RepositoryContractTest, ArchivesAndRestoresAccount) {
  const Account account = this->AddAccount("Old card");

  ASSERT_TRUE(this->repos_.accounts.SetArchived(account.id, true));
  EXPECT_TRUE(this->repos_.accounts.Get(account.id)->archived);
  ASSERT_TRUE(this->repos_.accounts.SetArchived(account.id, false));
  EXPECT_FALSE(this->repos_.accounts.Get(account.id)->archived);
}

TYPED_TEST(RepositoryContractTest, ArchivingUnknownAccountIsNotFound) {
  const Status status = this->repos_.accounts.SetArchived(AccountId(999), true);

  ASSERT_FALSE(status.has_value());
  EXPECT_EQ(status.error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, StoresWhetherAnAccountMayGoBelowZero) {
  auto& accounts = this->repos_.accounts;
  const Account cash = this->AddAccount("Cash");
  const Account card =
      accounts
          .Add(
              {.name = "Credit card", .currency = kEur, .allow_negative = true})
          .value();

  EXPECT_FALSE(accounts.Get(cash.id)->allow_negative);
  EXPECT_TRUE(card.allow_negative);
  EXPECT_EQ(accounts.Get(card.id), card);

  ASSERT_TRUE(accounts.SetAllowNegative(cash.id, true));
  EXPECT_TRUE(accounts.Get(cash.id)->allow_negative);
  ASSERT_TRUE(accounts.SetAllowNegative(card.id, false));
  EXPECT_FALSE(accounts.GetByName("Credit card")->allow_negative);

  const Status unknown = accounts.SetAllowNegative(AccountId(999), true);
  ASSERT_FALSE(unknown.has_value());
  EXPECT_EQ(unknown.error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, RenamesAccount) {
  const Account account = this->AddAccount("Card");

  ASSERT_TRUE(this->repos_.accounts.Rename(account.id, "Visa"));
  EXPECT_EQ(this->repos_.accounts.Get(account.id)->name, "Visa");
  EXPECT_EQ(this->repos_.accounts.GetByName("Card").error().code,
            ErrorCode::kNotFound);
  // Its own name again is not a duplicate.
  EXPECT_TRUE(this->repos_.accounts.Rename(account.id, "Visa"));
}

TYPED_TEST(RepositoryContractTest, RenameIsRefusedForUnknownOrTakenNames) {
  const Account card = this->AddAccount("Card");
  this->AddAccount("Cash");

  const Status unknown = this->repos_.accounts.Rename(AccountId(999), "X");
  const Status taken = this->repos_.accounts.Rename(card.id, "Cash");

  ASSERT_FALSE(unknown.has_value());
  EXPECT_EQ(unknown.error().code, ErrorCode::kNotFound);
  ASSERT_FALSE(taken.has_value());
  EXPECT_EQ(taken.error().code, ErrorCode::kStorage);
}

// --- People and debt accounts (ADR-0023)
// ---------------------------------------------------------------

TYPED_TEST(RepositoryContractTest, StoresPeople) {
  auto& persons = this->repos_.persons;
  const Person anna = this->AddPerson("Anna");
  const Person boris = this->AddPerson("Boris");

  EXPECT_NE(anna.id, boris.id);
  EXPECT_EQ(anna.name, "Anna");
  EXPECT_FALSE(anna.archived);
  EXPECT_EQ(persons.Get(anna.id), anna);
  EXPECT_EQ(persons.GetByName("Boris"), boris);
  EXPECT_EQ(persons.List(), (std::vector<Person>{anna, boris}));
  EXPECT_EQ(persons.Get(PersonId(999)).error().code, ErrorCode::kNotFound);
  EXPECT_EQ(persons.GetByName("anna").error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, StorageRejectsDuplicatePersonNames) {
  auto& persons = this->repos_.persons;
  const Person anna = this->AddPerson("Anna");
  const Person boris = this->AddPerson("Boris");

  EXPECT_EQ(persons.Add("Anna").error().code, ErrorCode::kStorage);
  EXPECT_EQ(persons.Rename(boris.id, "Anna").error().code, ErrorCode::kStorage);
  ASSERT_TRUE(persons.Rename(anna.id, "Anya"));
  EXPECT_EQ(persons.Get(anna.id)->name, "Anya");
  EXPECT_EQ(persons.Rename(PersonId(999), "X").error().code,
            ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, StoresDebtAccounts) {
  auto& accounts = this->repos_.accounts;
  const Person anna = this->AddPerson("Anna");

  const Result<Account> eur = accounts.AddDebtAccount(anna.id, kEur);

  ASSERT_TRUE(eur.has_value()) << eur.error().message;
  EXPECT_EQ(eur->person_id, anna.id);
  EXPECT_TRUE(eur->is_debt());
  EXPECT_EQ(eur->name, "");
  EXPECT_EQ(eur->currency, kEur);
  EXPECT_TRUE(eur->allow_negative);
  EXPECT_FALSE(eur->archived);
  EXPECT_EQ(accounts.Get(eur->id), eur);
  EXPECT_EQ(accounts.GetDebtAccount(anna.id, kEur), eur);
  EXPECT_EQ(accounts.GetDebtAccount(anna.id, kUsd).error().code,
            ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, KeepsDebtAccountsApartFromOwnAccounts) {
  auto& accounts = this->repos_.accounts;
  const Account cash = this->AddAccount("Cash");
  const Person anna = this->AddPerson("Anna");
  const Person boris = this->AddPerson("Boris");
  const Account anna_eur = accounts.AddDebtAccount(anna.id, kEur).value();
  const Account boris_eur = accounts.AddDebtAccount(boris.id, kEur).value();
  const Account anna_usd = accounts.AddDebtAccount(anna.id, kUsd).value();

  EXPECT_EQ(accounts.List(), (std::vector<Account>{cash}));
  EXPECT_EQ(accounts.ListDebtAccounts(),
            (std::vector<Account>{anna_eur, boris_eur, anna_usd}));
  // A debt account has no name to be found by.
  EXPECT_EQ(accounts.GetByName("").error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest,
           StorageRejectsASecondDebtAccountInACurrency) {
  auto& accounts = this->repos_.accounts;
  const Person anna = this->AddPerson("Anna");
  ASSERT_TRUE(accounts.AddDebtAccount(anna.id, kEur).has_value());

  const Result<Account> again = accounts.AddDebtAccount(anna.id, kEur);

  ASSERT_FALSE(again.has_value());
  EXPECT_EQ(again.error().code, ErrorCode::kStorage);
}

TYPED_TEST(RepositoryContractTest, ArchivesAPersonWithTheirDebtAccounts) {
  auto& accounts = this->repos_.accounts;
  auto& persons = this->repos_.persons;
  const Person anna = this->AddPerson("Anna");
  const Person boris = this->AddPerson("Boris");
  const Account anna_eur = accounts.AddDebtAccount(anna.id, kEur).value();
  const Account anna_usd = accounts.AddDebtAccount(anna.id, kUsd).value();
  const Account boris_eur = accounts.AddDebtAccount(boris.id, kEur).value();

  ASSERT_TRUE(persons.SetArchived(anna.id, true));

  EXPECT_TRUE(persons.Get(anna.id)->archived);
  EXPECT_TRUE(accounts.Get(anna_eur.id)->archived);
  EXPECT_TRUE(accounts.Get(anna_usd.id)->archived);
  EXPECT_FALSE(accounts.Get(boris_eur.id)->archived);

  ASSERT_TRUE(persons.SetArchived(anna.id, false));

  EXPECT_FALSE(persons.Get(anna.id)->archived);
  EXPECT_FALSE(accounts.Get(anna_eur.id)->archived);
  EXPECT_EQ(persons.SetArchived(PersonId(999), true).error().code,
            ErrorCode::kNotFound);
}

// A joint expense (ADR-0023) comes back with its shares in order, and the
// filters find it once.
TYPED_TEST(RepositoryContractTest, StoresAndLoadsAJointExpense) {
  auto& operations = this->repos_.operations;
  const Account card = this->AddAccount("Card");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Person anna = this->AddPerson("Anna");
  const Person boris = this->AddPerson("Boris");
  const Account anna_eur =
      this->repos_.accounts.AddDebtAccount(anna.id, kEur).value();
  const Account boris_eur =
      this->repos_.accounts.AddDebtAccount(boris.id, kEur).value();
  const OperationDraft dinner =
      OperationDraft::Expense(
          Date(2026, 12, 9), card.id, food.id, Eur(9000), "dinner",
          {
              {.account_id = boris_eur.id, .amount = Eur(2000)},
              {.account_id = anna_eur.id, .amount = Eur(3000)},
          })
          .value();

  const Result<Operation> stored = operations.Add(dinner);

  ASSERT_TRUE(stored.has_value()) << stored.error().message;
  EXPECT_EQ(operations.Get(stored->id)->draft, dinner);
  EXPECT_EQ(operations.List({.account_id = anna_eur.id}),
            (std::vector<Operation>{*stored}));
  EXPECT_EQ(operations.List({.category_id = food.id}),
            (std::vector<Operation>{*stored}));
  EXPECT_EQ(operations.List({.person_id = boris.id}),
            (std::vector<Operation>{*stored}));
  EXPECT_EQ(operations.SumMovements(card.id, std::nullopt), -9000);
  EXPECT_EQ(operations.SumMovements(anna_eur.id, std::nullopt), 3000);

  // Replaced by a plain expense, the shares are gone.
  const OperationDraft alone =
      OperationDraft::Expense(Date(2026, 12, 9), card.id, food.id, Eur(9000),
                              "dinner")
          .value();
  ASSERT_TRUE(operations.Replace(stored->id, alone).has_value());
  EXPECT_EQ(operations.Get(stored->id)->draft, alone);
  EXPECT_EQ(operations.SumMovements(boris_eur.id, std::nullopt), 0);
}

// The person filter finds the operations on any of the person's debt
// accounts, in every currency, and nothing else.
TYPED_TEST(RepositoryContractTest, FiltersOperationsByPerson) {
  auto& operations = this->repos_.operations;
  const Account card = this->AddAccount("Card");
  const Account dollars = this->AddAccount("Dollars", kUsd);
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Person anna = this->AddPerson("Anna");
  const Person boris = this->AddPerson("Boris");
  const Account anna_eur =
      this->repos_.accounts.AddDebtAccount(anna.id, kEur).value();
  const Account anna_usd =
      this->repos_.accounts.AddDebtAccount(anna.id, kUsd).value();
  const Account boris_eur =
      this->repos_.accounts.AddDebtAccount(boris.id, kEur).value();
  const auto add = [&](const Result<OperationDraft>& draft) {
    return operations.Add(draft.value()).value();
  };
  const Operation lent = add(OperationDraft::Transfer(
      Date(2026, 12, 1), card.id, Eur(1000), anna_eur.id, Eur(1000), ""));
  add(OperationDraft::Transfer(Date(2026, 12, 2), card.id, Eur(500),
                               boris_eur.id, Eur(500), ""));
  const Operation repaid = add(OperationDraft::Transfer(
      Date(2026, 12, 3), anna_usd.id, Usd(200), dollars.id, Usd(200), ""));
  add(OperationDraft::Expense(Date(2026, 12, 4), card.id, food.id, Eur(300),
                              ""));

  EXPECT_EQ(operations.List({.person_id = anna.id}),
            (std::vector<Operation>{lent, repaid}));
  EXPECT_EQ(operations.List({.person_id = PersonId(999)}),
            std::vector<Operation>{});
}

// --- Categories
// ---------------------------------------------------------------

TYPED_TEST(RepositoryContractTest, StoresGroupsAndCategories) {
  const Category food = this->AddGroup("Food", CategoryKind::kExpense);
  const Result<Category> restaurants =
      this->repos_.categories.Add({.name = "Restaurants",
                                   .kind = CategoryKind::kExpense,
                                   .parent_id = food.id});
  const Category transport =
      this->AddCategory("Transport", CategoryKind::kExpense);

  ASSERT_TRUE(restaurants.has_value()) << restaurants.error().message;
  EXPECT_TRUE(food.is_group);
  EXPECT_FALSE(restaurants->is_group);
  EXPECT_EQ(this->repos_.categories.Get(food.id), food);
  EXPECT_EQ(this->repos_.categories.Get(restaurants->id), restaurants);
  EXPECT_EQ(restaurants->parent_id, food.id);
  EXPECT_EQ(this->repos_.categories.List(),
            (std::vector<Category>{food, *restaurants, transport}));
}

// The database defends the rules of ADR-0015 itself (migration 0003). The
// services check them first, so a refusal here is a storage error.
TYPED_TEST(RepositoryContractTest, StorageRejectsGroupWithAParent) {
  const Category food = this->AddGroup("Food", CategoryKind::kExpense);

  const Result<Category> group =
      this->repos_.categories.Add({.name = "Snacks",
                                   .kind = CategoryKind::kExpense,
                                   .parent_id = food.id,
                                   .is_group = true});

  ASSERT_FALSE(group.has_value());
  EXPECT_EQ(group.error().code, ErrorCode::kStorage);
}

TYPED_TEST(RepositoryContractTest, StorageRejectsCategoryOutsideAGroup) {
  const Category transport =
      this->AddCategory("Transport", CategoryKind::kExpense);
  const Category salary = this->AddGroup("Salary", CategoryKind::kIncome);

  // Under a category, under a group of the other kind, under nothing.
  for (const CategoryId parent_id :
       {transport.id, salary.id, CategoryId(999)}) {
    const Result<Category> category =
        this->repos_.categories.Add({.name = "Taxi",
                                     .kind = CategoryKind::kExpense,
                                     .parent_id = parent_id});

    ASSERT_FALSE(category.has_value()) << parent_id.value();
    EXPECT_EQ(category.error().code, ErrorCode::kStorage);
  }
}

TYPED_TEST(RepositoryContractTest, StorageRejectsOperationOnAGroup) {
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddGroup("Food", CategoryKind::kExpense);

  const Result<Operation> operation = this->repos_.operations.Add(
      OperationDraft::Expense(Date(2026, 10, 18), cash.id, food.id, Eur(100),
                              "")
          .value());

  ASSERT_FALSE(operation.has_value());
  EXPECT_EQ(operation.error().code, ErrorCode::kStorage);
  EXPECT_EQ(this->repos_.operations.List({})->size(), 0U);
}

TYPED_TEST(RepositoryContractTest, FindsCategoryByName) {
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);

  EXPECT_EQ(this->repos_.categories.GetByName("Food"), food);
  EXPECT_EQ(this->repos_.categories.GetByName("Drinks").error().code,
            ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, RenamesCategory) {
  const Category food = this->AddGroup("Food", CategoryKind::kExpense);

  ASSERT_TRUE(this->repos_.categories.Rename(food.id, "Eating"));
  const Result<Category> renamed = this->repos_.categories.Get(food.id);
  ASSERT_TRUE(renamed.has_value());
  EXPECT_EQ(renamed->name, "Eating");
  EXPECT_TRUE(renamed->is_group);  // nothing else changes
  // Its own name again is not a duplicate.
  EXPECT_TRUE(this->repos_.categories.Rename(food.id, "Eating"));
}

TYPED_TEST(RepositoryContractTest,
           CategoryRenameIsRefusedForUnknownOrTakenNames) {
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  this->AddCategory("Salary", CategoryKind::kIncome);

  const Status unknown = this->repos_.categories.Rename(CategoryId(999), "X");
  const Status taken = this->repos_.categories.Rename(food.id, "Salary");

  ASSERT_FALSE(unknown.has_value());
  EXPECT_EQ(unknown.error().code, ErrorCode::kNotFound);
  ASSERT_FALSE(taken.has_value());
  EXPECT_EQ(taken.error().code, ErrorCode::kStorage);
}

TYPED_TEST(RepositoryContractTest, UnknownCategoryIsNotFound) {
  const Result<Category> category =
      this->repos_.categories.Get(CategoryId(999));

  ASSERT_FALSE(category.has_value());
  EXPECT_EQ(category.error().code, ErrorCode::kNotFound);
}

// --- Operations
// ---------------------------------------------------------------

TYPED_TEST(RepositoryContractTest, StoresAndLoadsEveryOperationType) {
  const Account cash = this->AddAccount("Cash EUR");
  const Account dollars = this->AddAccount("Cash USD", kUsd);
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Category salary = this->AddCategory("Salary", CategoryKind::kIncome);

  const std::vector<OperationDraft> drafts{
      OperationDraft::Expense(Date(2026, 10, 18), cash.id, food.id, Eur(1250),
                              "lunch")
          .value(),
      OperationDraft::Income(Date(2026, 10, 1), cash.id, salary.id, Eur(300000),
                             "")
          .value(),
      OperationDraft::Transfer(Date(2026, 10, 3), cash.id, Eur(10000),
                               dollars.id, Usd(10850), "exchange")
          .value(),
      // Refunds of the first operation, and without a link.
      OperationDraft::Refund(Date(2026, 10, 20), cash.id, food.id, Eur(250),
                             "returned", OperationId(1))
          .value(),
      OperationDraft::Refund(Date(2026, 10, 21), cash.id, food.id, Eur(100),
                             "cashback", std::nullopt)
          .value(),
  };

  for (const OperationDraft& draft : drafts) {
    const Result<Operation> stored = this->repos_.operations.Add(draft);
    ASSERT_TRUE(stored.has_value()) << stored.error().message;
    EXPECT_EQ(stored->draft, draft);
    EXPECT_EQ(this->repos_.operations.Get(stored->id), stored);
  }
  EXPECT_EQ(this->repos_.operations.SumMovements(cash.id, std::nullopt),
            -1250 + 300000 - 10000 + 250 + 100);
}

// --- Refunds (ADR-0022)

TYPED_TEST(RepositoryContractTest, StorageRejectsARefundOfAMissingOperation) {
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);

  const Result<Operation> refund = this->repos_.operations.Add(
      OperationDraft::Refund(Date(2026, 10, 20), cash.id, food.id, Eur(250), "",
                             OperationId(999))
          .value());

  ASSERT_FALSE(refund.has_value());
  EXPECT_EQ(refund.error().code, ErrorCode::kStorage);
  EXPECT_EQ(this->repos_.operations.List({})->size(), 0U);
}

TYPED_TEST(RepositoryContractTest, ListsTheRefundsOfAnExpense) {
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  const auto add = [&](const Result<OperationDraft>& draft) {
    return operations.Add(draft.value()).value();
  };
  const Operation ticket = add(OperationDraft::Expense(
      Date(2026, 10, 1), cash.id, food.id, Eur(10000), "ticket"));
  const Operation other = add(OperationDraft::Expense(
      Date(2026, 10, 2), cash.id, food.id, Eur(500), ""));
  const Operation second = add(OperationDraft::Refund(
      Date(2026, 10, 9), cash.id, food.id, Eur(4000), "", ticket.id));
  add(OperationDraft::Refund(Date(2026, 10, 5), cash.id, food.id, Eur(100), "",
                             other.id));
  add(OperationDraft::Refund(Date(2026, 10, 6), cash.id, food.id, Eur(100), "",
                             std::nullopt));
  const Operation first = add(OperationDraft::Refund(
      Date(2026, 10, 8), cash.id, food.id, Eur(5000), "", ticket.id));

  EXPECT_EQ(operations.List({.refund_of = ticket.id}),
            (std::vector<Operation>{first, second}));
}

TYPED_TEST(RepositoryContractTest, SumsTheRefundsOfEachExpense) {
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  const auto add = [&](const Result<OperationDraft>& draft) {
    return operations.Add(draft.value()).value();
  };
  const auto expense = [&](std::int64_t cents) {
    return add(OperationDraft::Expense(Date(2026, 10, 1), cash.id, food.id,
                                       Eur(cents), ""));
  };
  const auto refund = [&](std::int64_t cents, OperationId of) {
    add(OperationDraft::Refund(Date(2026, 10, 8), cash.id, food.id, Eur(cents),
                               "", of));
  };
  const Operation ticket = expense(10000);
  const Operation hotel = expense(50000);
  const Operation lunch = expense(1200);  // no refunds
  const Operation shoes = expense(8000);  // refunds, but not asked for
  refund(4000, hotel.id);
  refund(5000, ticket.id);
  refund(2500, hotel.id);
  refund(8000, shoes.id);
  // A refund without a link counts for no expense.
  add(OperationDraft::Refund(Date(2026, 10, 8), cash.id, food.id, Eur(100), "",
                             std::nullopt));

  EXPECT_EQ(operations.SumRefunds({hotel.id, lunch.id, ticket.id}),
            (std::vector<RefundedTotal>{
                {.expense_id = ticket.id, .minor_units = 5000},
                {.expense_id = hotel.id, .minor_units = 6500},
            }));
  EXPECT_EQ(operations.SumRefunds({}), std::vector<RefundedTotal>{});
}

TYPED_TEST(RepositoryContractTest, StorageRefusesDeletingAnExpenseWithRefunds) {
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  const Operation ticket =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 1), cash.id, food.id,
                                       Eur(10000), "")
                   .value())
          .value();
  const Operation refund =
      operations
          .Add(OperationDraft::Refund(Date(2026, 10, 8), cash.id, food.id,
                                      Eur(5000), "", ticket.id)
                   .value())
          .value();

  const Status refused = operations.Delete(ticket.id);

  ASSERT_FALSE(refused.has_value());
  EXPECT_EQ(refused.error().code, ErrorCode::kStorage);
  EXPECT_EQ(operations.Get(ticket.id), ticket);
  // Without its refunds it can go.
  ASSERT_TRUE(operations.Delete(refund.id));
  EXPECT_TRUE(operations.Delete(ticket.id));
}

TYPED_TEST(RepositoryContractTest, RefundsFollowTheCategoryOfTheirExpense) {
  const Account cash = this->AddAccount("Cash EUR");
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Category travel = this->AddCategory("Travel", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  const Operation ticket =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 1), cash.id, food.id,
                                       Eur(10000), "ticket")
                   .value())
          .value();
  const OperationDraft refund =
      OperationDraft::Refund(Date(2026, 10, 8), card.id, food.id, Eur(5000),
                             "half", ticket.id)
          .value();
  const Operation linked = operations.Add(refund).value();
  const Operation unlinked =
      operations
          .Add(OperationDraft::Refund(Date(2026, 10, 8), card.id, food.id,
                                      Eur(100), "", std::nullopt)
                   .value())
          .value();

  ASSERT_TRUE(operations.Replace(
      ticket.id, OperationDraft::Expense(Date(2026, 10, 1), cash.id, travel.id,
                                         Eur(10000), "ticket")
                     .value()));

  EXPECT_EQ(operations.Get(linked.id)->draft,
            OperationDraft::Refund(Date(2026, 10, 8), card.id, travel.id,
                                   Eur(5000), "half", ticket.id)
                .value());
  EXPECT_EQ(operations.Get(unlinked.id), unlinked);
}

TYPED_TEST(RepositoryContractTest, UnknownOperationIsNotFound) {
  const Result<Operation> operation =
      this->repos_.operations.Get(OperationId(999));

  ASSERT_FALSE(operation.has_value());
  EXPECT_EQ(operation.error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, ListsOperationsByDateAndFilter) {
  const Account card = this->AddAccount("Card EUR");
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  // Entered out of date order: the list is ordered by date, then by entry.
  const Operation late =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 20), cash.id, food.id,
                                       Eur(300), "late")
                   .value())
          .value();
  const Operation transfer =
      operations
          .Add(OperationDraft::Transfer(Date(2026, 10, 5), card.id, Eur(5000),
                                        cash.id, Eur(5000), "ATM")
                   .value())
          .value();
  const Operation early =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 5), card.id, food.id,
                                       Eur(100), "same day, entered later")
                   .value())
          .value();

  EXPECT_EQ(operations.List({}),
            (std::vector<Operation>{transfer, early, late}));
  EXPECT_EQ(operations.List({.from = Date(2026, 10, 6),
                             .to = std::nullopt,
                             .account_id = std::nullopt}),
            (std::vector<Operation>{late}));
  EXPECT_EQ(operations.List({.from = std::nullopt,
                             .to = Date(2026, 10, 5),
                             .account_id = std::nullopt}),
            (std::vector<Operation>{transfer, early}));
  // A transfer belongs to both of its accounts.
  EXPECT_EQ(
      operations.List(
          {.from = std::nullopt, .to = std::nullopt, .account_id = cash.id}),
      (std::vector<Operation>{transfer, late}));
  EXPECT_EQ(operations.List({.from = Date(2026, 11, 1),
                             .to = std::nullopt,
                             .account_id = std::nullopt}),
            (std::vector<Operation>{}));
}

// --- Journal filters, Replace and Delete (ADR-0019)

TYPED_TEST(RepositoryContractTest, FiltersByCategoryOrItsGroup) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddGroup("Food", CategoryKind::kExpense);
  const Category cafe =
      this->AddCategory("Cafe", CategoryKind::kExpense, food.id);
  const Category taxi = this->AddCategory("Taxi", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  std::vector<Operation> added;
  for (const Category& category : {cafe, taxi}) {
    added.push_back(operations
                        .Add(OperationDraft::Expense(Date(2026, 10, 1), card.id,
                                                     category.id, Eur(100), "")
                                 .value())
                        .value());
  }

  EXPECT_EQ(operations.List({.category_id = taxi.id}),
            std::vector<Operation>{added.at(1)});
  // A group: all of its categories.
  EXPECT_EQ(operations.List({.category_id = food.id}),
            std::vector<Operation>{added.at(0)});
}

TYPED_TEST(RepositoryContractTest, FiltersByCommentLikeSqlitesLike) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  std::vector<Operation> added;
  for (const std::string_view comment :
       {"Lunch at the CAFE", "кофе", "100% juice", "a_b", "axb"}) {
    added.push_back(
        operations
            .Add(OperationDraft::Expense(Date(2026, 10, 1), card.id, food.id,
                                         Eur(100), std::string(comment))
                     .value())
            .value());
  }
  const auto with_comment = [&](const std::string& text) {
    return operations.List({.comment_contains = text});
  };

  // Case is ignored for Latin letters...
  EXPECT_EQ(with_comment("cafe"), std::vector<Operation>{added.at(0)});
  // ...but not for Cyrillic ones (a SQLite limitation, ADR-0019).
  EXPECT_EQ(with_comment("Кофе"), std::vector<Operation>{});
  EXPECT_EQ(with_comment("кофе"), std::vector<Operation>{added.at(1)});
  // % and _ mean themselves, not "anything".
  EXPECT_EQ(with_comment("%"), std::vector<Operation>{added.at(2)});
  EXPECT_EQ(with_comment("a_b"), std::vector<Operation>{added.at(3)});
}

TYPED_TEST(RepositoryContractTest, ListsNewestFirstWithALimit) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  std::vector<Operation> added;
  // Entered in this order; two on the same day.
  for (const auto& date :
       {Date(2026, 10, 5), Date(2026, 10, 1), Date(2026, 10, 5)}) {
    added.push_back(
        operations
            .Add(OperationDraft::Expense(date, card.id, food.id, Eur(100), "")
                     .value())
            .value());
  }

  EXPECT_EQ(operations.List({.order = OperationOrder::kNewestFirst}),
            (std::vector<Operation>{added.at(2), added.at(0), added.at(1)}));
  EXPECT_EQ(
      operations.List({.order = OperationOrder::kNewestFirst, .limit = 2}),
      (std::vector<Operation>{added.at(2), added.at(0)}));
  EXPECT_EQ(operations.List({.limit = 1}), std::vector<Operation>{added.at(1)});
}

TYPED_TEST(RepositoryContractTest, ReplacesAnOperationKeepingItsId) {
  const Account card = this->AddAccount("Card EUR");
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  const Operation expense =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 1), card.id, food.id,
                                       Eur(1250), "lunch")
                   .value())
          .value();
  // Even another type: the movements are replaced as a whole.
  const OperationDraft transfer =
      OperationDraft::Transfer(Date(2026, 10, 2), card.id, Eur(5000), cash.id,
                               Eur(5000), "ATM")
          .value();

  const Result<Operation> replaced = operations.Replace(expense.id, transfer);

  ASSERT_TRUE(replaced.has_value()) << replaced.error().message;
  EXPECT_EQ(replaced->id, expense.id);
  EXPECT_EQ(operations.Get(expense.id)->draft, transfer);
  EXPECT_EQ(operations.SumMovements(card.id, std::nullopt), -5000);
  EXPECT_EQ(operations.SumMovements(cash.id, std::nullopt), 5000);
  EXPECT_EQ(operations.List({})->size(), 1U);
}

TYPED_TEST(RepositoryContractTest, ARefusedReplaceKeepsTheOldOperation) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddGroup("Food", CategoryKind::kExpense);
  const Category cafe =
      this->AddCategory("Cafe", CategoryKind::kExpense, food.id);
  auto& operations = this->repos_.operations;
  const Operation expense =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 1), card.id, cafe.id,
                                       Eur(100), "")
                   .value())
          .value();

  // The database refuses a movement on a group (migration 0003).
  const Result<Operation> replaced = operations.Replace(
      expense.id,
      OperationDraft::Expense(Date(2026, 10, 1), card.id, food.id, Eur(999), "")
          .value());

  ASSERT_FALSE(replaced.has_value());
  EXPECT_EQ(replaced.error().code, ErrorCode::kStorage);
  EXPECT_EQ(operations.Get(expense.id), expense);
  EXPECT_EQ(operations.SumMovements(card.id, std::nullopt), -100);
}

TYPED_TEST(RepositoryContractTest, DeletesAnOperation) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  const Operation expense =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 1), card.id, food.id,
                                       Eur(100), "")
                   .value())
          .value();

  ASSERT_TRUE(operations.Delete(expense.id));

  EXPECT_EQ(operations.Get(expense.id).error().code, ErrorCode::kNotFound);
  EXPECT_EQ(operations.SumMovements(card.id, std::nullopt), 0);
}

TYPED_TEST(RepositoryContractTest, ReplaceAndDeleteOfAnUnknownIdAreNotFound) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const OperationDraft draft =
      OperationDraft::Expense(Date(2026, 10, 1), card.id, food.id, Eur(100), "")
          .value();

  EXPECT_EQ(
      this->repos_.operations.Replace(OperationId(999), draft).error().code,
      ErrorCode::kNotFound);
  EXPECT_EQ(this->repos_.operations.Delete(OperationId(999)).error().code,
            ErrorCode::kNotFound);
  EXPECT_EQ(this->repos_.operations.List({})->size(), 0U);
}

TYPED_TEST(RepositoryContractTest, LatestIsTheLastEnteredOfItsType) {
  const Account card = this->AddAccount("Card EUR");
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  auto& operations = this->repos_.operations;
  ASSERT_TRUE(
      operations.Add(OperationDraft::Expense(Date(2026, 10, 20), card.id,
                                             food.id, Eur(100), "")
                         .value()));
  // Entered later, dated earlier: still the latest one (ADR-0017).
  const Operation last =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 1), cash.id, food.id,
                                       Eur(200), "")
                   .value())
          .value();

  EXPECT_EQ(operations.Latest(OperationType::kExpense), last);
  EXPECT_EQ(operations.Latest(OperationType::kTransfer).error().code,
            ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, RecentCategoriesNewestFirstEachOnce) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Category taxi = this->AddCategory("Taxi", CategoryKind::kExpense);
  const Category cafe = this->AddCategory("Cafe", CategoryKind::kExpense);
  const Category salary = this->AddCategory("Salary", CategoryKind::kIncome);
  auto& operations = this->repos_.operations;
  // Entered in this order: Food, Taxi, Food, salary, Cafe.
  for (const Category& category : {food, taxi, food, salary, cafe}) {
    const bool income = category.kind == CategoryKind::kIncome;
    ASSERT_TRUE(operations.Add(
        (income ? OperationDraft::Income(Date(2026, 10, 1), card.id,
                                         category.id, Eur(100), "")
                : OperationDraft::Expense(Date(2026, 10, 1), card.id,
                                          category.id, Eur(100), ""))
            .value()));
  }

  EXPECT_EQ(operations.RecentCategories(OperationType::kExpense, 10),
            (std::vector<CategoryId>{cafe.id, food.id, taxi.id}));
  EXPECT_EQ(operations.RecentCategories(OperationType::kExpense, 2),
            (std::vector<CategoryId>{cafe.id, food.id}));
  EXPECT_EQ(operations.RecentCategories(OperationType::kIncome, 10),
            (std::vector<CategoryId>{salary.id}));
  EXPECT_EQ(operations.RecentCategories(OperationType::kTransfer, 10),
            std::vector<CategoryId>{});
}

TYPED_TEST(RepositoryContractTest, SumOfAnAccountWithoutMovementsIsZero) {
  const Account cash = this->AddAccount("Cash EUR");

  EXPECT_EQ(this->repos_.operations.SumMovements(cash.id, std::nullopt), 0);
}

TYPED_TEST(RepositoryContractTest, SumsSignedMovementsUpToADate) {
  const Account card = this->AddAccount("Card EUR");
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Category salary = this->AddCategory("Salary", CategoryKind::kIncome);
  auto& operations = this->repos_.operations;
  ASSERT_TRUE(operations.Add(OperationDraft::Income(Date(2026, 10, 1), card.id,
                                                    salary.id, Eur(300000), "")
                                 .value()));
  ASSERT_TRUE(
      operations.Add(OperationDraft::Transfer(Date(2026, 10, 2), card.id,
                                              Eur(5000), cash.id, Eur(5000), "")
                         .value()));
  ASSERT_TRUE(
      operations.Add(OperationDraft::Expense(Date(2026, 10, 15), card.id,
                                             food.id, Eur(2000), "")
                         .value()));

  EXPECT_EQ(operations.SumMovements(card.id, std::nullopt), 293000);
  EXPECT_EQ(operations.SumMovements(cash.id, std::nullopt), 5000);
  EXPECT_EQ(operations.SumMovements(card.id, Date(2026, 10, 14)), 295000);
  EXPECT_EQ(operations.SumMovements(card.id, Date(2026, 9, 30)), 0);
}

TYPED_TEST(RepositoryContractTest, FindsTheLowestEndOfDayBalance) {
  const Account card = this->AddCardWithUpsAndDowns();
  auto& operations = this->repos_.operations;

  // -2.00 on 10 Oct and again on 20 Oct: the first day is returned.
  EXPECT_EQ(
      operations.FindLowestBalance(card.id, Date(2026, 10, 1), std::nullopt),
      (LowestBalance{.date = Date(2026, 10, 10), .minor_units = -200}));
  // There is no order within a day: 3 Oct ends at 1.00, never at -5.00.
  EXPECT_EQ(operations.FindLowestBalance(card.id, Date(2026, 10, 1),
                                         Date(2026, 10, 10)),
            (LowestBalance{.date = Date(2026, 10, 3), .minor_units = 100}));
  // From a day with a higher balance; from before the first operation.
  EXPECT_EQ(
      operations.FindLowestBalance(card.id, Date(2026, 10, 12), std::nullopt),
      (LowestBalance{.date = Date(2026, 10, 20), .minor_units = -200}));
  EXPECT_EQ(operations.FindLowestBalance(card.id, Date(2026, 9, 15),
                                         Date(2026, 10, 1)),
            (LowestBalance{.date = Date(2026, 9, 15), .minor_units = 0}));
}

TYPED_TEST(RepositoryContractTest, LowestBalanceAlwaysCountsTheFirstDay) {
  const Account card = this->AddCardWithUpsAndDowns();
  auto& operations = this->repos_.operations;

  // The balance at the end of `from`, even with no movement on that day.
  EXPECT_EQ(
      operations.FindLowestBalance(card.id, Date(2026, 10, 25), std::nullopt),
      (LowestBalance{.date = Date(2026, 10, 25), .minor_units = -200}));
  EXPECT_EQ(operations.FindLowestBalance(card.id, Date(2026, 10, 15),
                                         Date(2026, 10, 16)),
            (LowestBalance{.date = Date(2026, 10, 15), .minor_units = 300}));
  // A later day only counts if it is lower: 12 Oct (3.00) is not.
  EXPECT_EQ(operations.FindLowestBalance(card.id, Date(2026, 10, 10),
                                         Date(2026, 10, 20)),
            (LowestBalance{.date = Date(2026, 10, 10), .minor_units = -200}));
}

TYPED_TEST(RepositoryContractTest,
           LowestBalanceOfAnAccountWithoutMovementsIsZero) {
  const Account cash = this->AddAccount("Cash EUR");

  EXPECT_EQ(this->repos_.operations.FindLowestBalance(
                cash.id, Date(2026, 10, 1), std::nullopt),
            (LowestBalance{.date = Date(2026, 10, 1), .minor_units = 0}));
}

// --- Income/expense report sums (ADR-0025)
// ----------------------------------------------

// One row per category and currency, ordered by category id and currency
// code, with the movements' signs; transfers have no category.
TYPED_TEST(RepositoryContractTest, SumsMovementsPerCategoryAndCurrency) {
  auto& operations = this->repos_.operations;
  const Account card = this->AddAccount("Card");
  const Account cash = this->AddAccount("Cash");
  const Account dollars = this->AddAccount("Dollars", kUsd);
  const Category food = this->AddGroup("Food", CategoryKind::kExpense);
  const Category groceries =
      this->AddCategory("Groceries", CategoryKind::kExpense, food.id);
  const Category salary = this->AddCategory("Salary", CategoryKind::kIncome);
  const auto add = [&](const Result<OperationDraft>& draft) {
    ASSERT_TRUE(operations.Add(draft.value()).has_value());
  };
  add(OperationDraft::Income(Date(2026, 12, 1), card.id, salary.id, Eur(200000),
                             ""));
  add(OperationDraft::Expense(Date(2026, 12, 2), dollars.id, groceries.id,
                              Usd(700), ""));
  add(OperationDraft::Expense(Date(2026, 12, 3), card.id, groceries.id,
                              Eur(1250), ""));
  add(OperationDraft::Expense(Date(2026, 12, 4), cash.id, groceries.id,
                              Eur(400), ""));
  add(OperationDraft::Transfer(Date(2026, 12, 5), card.id, Eur(5000), cash.id,
                               Eur(5000), ""));

  EXPECT_EQ(
      operations.SumByCategory({}),
      (std::vector<CategorySum>{
          {.category_id = groceries.id, .currency = kEur, .minor_units = -1650},
          {.category_id = groceries.id, .currency = kUsd, .minor_units = -700},
          {.category_id = salary.id, .currency = kEur, .minor_units = 200000},
      }));
}

TYPED_TEST(RepositoryContractTest, SumsNothingWithoutOperations) {
  this->AddAccount("Card");
  EXPECT_EQ(this->repos_.operations.SumByCategory({}),
            std::vector<CategorySum>{});
}

// The shares carry the expense's category: the sum is minus your share,
// also when an account filter picks the operation (on operations, not
// movements).
TYPED_TEST(RepositoryContractTest, JointExpenseSumsToYourShare) {
  auto& operations = this->repos_.operations;
  const Account card = this->AddAccount("Card");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Account anna_eur =
      this->repos_.accounts.AddDebtAccount(this->AddPerson("Anna").id, kEur)
          .value();
  const Account boris_eur =
      this->repos_.accounts.AddDebtAccount(this->AddPerson("Boris").id, kEur)
          .value();
  ASSERT_TRUE(
      operations
          .Add(OperationDraft::Expense(
                   Date(2026, 12, 9), card.id, food.id, Eur(9000), "",
                   {
                       {.account_id = anna_eur.id, .amount = Eur(3000)},
                       {.account_id = boris_eur.id, .amount = Eur(3000)},
                   })
                   .value())
          .has_value());
  const std::vector<CategorySum> your_share = {
      {.category_id = food.id, .currency = kEur, .minor_units = -3000},
  };

  EXPECT_EQ(operations.SumByCategory({}), your_share);
  EXPECT_EQ(operations.SumByCategory({.account_id = card.id}), your_share);
  EXPECT_EQ(operations.SumByCategory({.account_id = anna_eur.id}), your_share);
}

// A refund counts on its own date (cash basis): in a later month its
// category can sum to more than zero.
TYPED_TEST(RepositoryContractTest, RefundCountsOnItsOwnDate) {
  auto& operations = this->repos_.operations;
  const Account card = this->AddAccount("Card");
  const Category travel = this->AddCategory("Travel", CategoryKind::kExpense);
  const Operation ticket =
      operations
          .Add(OperationDraft::Expense(Date(2026, 10, 20), card.id, travel.id,
                                       Eur(8000), "")
                   .value())
          .value();
  ASSERT_TRUE(
      operations
          .Add(OperationDraft::Refund(Date(2026, 11, 2), card.id, travel.id,
                                      Eur(5000), "", ticket.id)
                   .value())
          .has_value());

  EXPECT_EQ(
      operations.SumByCategory(
          {.from = Date(2026, 10, 1), .to = Date(2026, 10, 31)}),
      (std::vector<CategorySum>{
          {.category_id = travel.id, .currency = kEur, .minor_units = -8000},
      }));
  EXPECT_EQ(
      operations.SumByCategory(
          {.from = Date(2026, 11, 1), .to = Date(2026, 11, 30)}),
      (std::vector<CategorySum>{
          {.category_id = travel.id, .currency = kEur, .minor_units = 5000},
      }));
  EXPECT_EQ(
      operations.SumByCategory({}),
      (std::vector<CategorySum>{
          {.category_id = travel.id, .currency = kEur, .minor_units = -3000},
      }));
}

// The journal's filters pick the operations: period and account; the limit
// does not apply.
TYPED_TEST(RepositoryContractTest, SumsThePeriodAndAccountTheFilterPicks) {
  const auto examples = this->AddFilterExamples();
  auto& operations = this->repos_.operations;

  EXPECT_EQ(operations.SumByCategory({.from = Date(2026, 12, 1), .limit = 1}),
            (std::vector<CategorySum>{
                EurSum(examples.groceries.id, -200),
                EurSum(examples.cafe.id, -400),
                EurSum(examples.rent.id, -800),
            }));
  EXPECT_EQ(operations.SumByCategory({.to = Date(2026, 11, 30)}),
            (std::vector<CategorySum>{EurSum(examples.groceries.id, -100)}));
  EXPECT_EQ(operations.SumByCategory({.account_id = examples.cash.id}),
            (std::vector<CategorySum>{EurSum(examples.cafe.id, -400)}));
}

// The journal's filters pick the operations: category (a group: its
// categories) and label.
TYPED_TEST(RepositoryContractTest, SumsTheCategoryAndLabelTheFilterPicks) {
  const auto examples = this->AddFilterExamples();
  auto& operations = this->repos_.operations;

  EXPECT_EQ(operations.SumByCategory({.category_id = examples.food.id}),
            (std::vector<CategorySum>{
                EurSum(examples.groceries.id, -300),
                EurSum(examples.cafe.id, -400),
            }));
  EXPECT_EQ(operations.SumByCategory({.category_id = examples.rent.id}),
            (std::vector<CategorySum>{EurSum(examples.rent.id, -800)}));
  EXPECT_EQ(operations.SumByCategory({.label_id = examples.trip.id}),
            (std::vector<CategorySum>{
                EurSum(examples.groceries.id, -200),
                EurSum(examples.cafe.id, -400),
            }));
}

// --- Exchange rates
// -----------------------------------------------------------

// "1 EUR = value / 10^8 USD", as the ECB publishes it.
ExchangeRate UsdRate(std::chrono::year_month_day date, std::int64_t value,
                     RateOrigin origin = RateOrigin::kEcb) {
  return ExchangeRate::Create({
                                  .currency = kUsd,
                                  .quote = kEur,
                                  .date = date,
                                  .base = RateBase::kQuote,
                                  .units = 1,
                                  .value = value,
                                  .origin = origin,
                              })
      .value();
}

TYPED_TEST(RepositoryContractTest, StoresEveryFieldOfARate) {
  const CurrencyCode rub("RUB");
  const CurrencyCode kzt("KZT");
  ASSERT_TRUE(this->repos_.currencies.Add(Currency::Create(rub, 2).value()));
  ASSERT_TRUE(this->repos_.currencies.Add(Currency::Create(kzt, 2).value()));
  // "100 KZT = 18.2363 RUB", as the CBR publishes it.
  const ExchangeRate rate =
      ExchangeRate::Create({
                               .currency = kzt,
                               .quote = rub,
                               .date = Date(2026, 12, 5),
                               .base = RateBase::kCurrency,
                               .units = 100,
                               .value = 1'823'630'000,
                               .origin = RateOrigin::kCbr,
                           })
          .value();

  ASSERT_TRUE(this->repos_.rates.Put(rate));

  EXPECT_EQ(this->repos_.rates.GetLatest(kzt, Date(2026, 12, 5)).value(), rate);
}

TYPED_TEST(RepositoryContractTest, GetsTheLatestRateOnOrBeforeADate) {
  auto& rates = this->repos_.rates;
  const ExchangeRate first = UsdRate(Date(2026, 12, 1), 108'000'000);
  const ExchangeRate second = UsdRate(Date(2026, 12, 4), 108'010'000);
  ASSERT_TRUE(rates.Put(second));
  ASSERT_TRUE(rates.Put(first));

  EXPECT_EQ(rates.GetLatest(kUsd, Date(2026, 11, 30)).value(),
            std::optional<ExchangeRate>());
  EXPECT_EQ(rates.GetLatest(kUsd, Date(2026, 12, 1)).value(), first);
  EXPECT_EQ(rates.GetLatest(kUsd, Date(2026, 12, 3)).value(), first);
  EXPECT_EQ(rates.GetLatest(kUsd, Date(2026, 12, 4)).value(), second);
  EXPECT_EQ(rates.GetLatest(kUsd, Date(2027, 1, 1)).value(), second);
  // Another currency's rates are not mixed in.
  EXPECT_EQ(rates.GetLatest(kEur, Date(2027, 1, 1)).value(),
            std::optional<ExchangeRate>());
}

TYPED_TEST(RepositoryContractTest, ARateReplacesTheRateOfTheSameDay) {
  auto& rates = this->repos_.rates;
  ASSERT_TRUE(rates.Put(UsdRate(Date(2026, 12, 4), 108'010'000)));
  const ExchangeRate manual =
      UsdRate(Date(2026, 12, 4), 107'500'000, RateOrigin::kManual);

  ASSERT_TRUE(rates.Put(manual));

  EXPECT_EQ(rates.List(kUsd), std::vector<ExchangeRate>{manual});
}

TYPED_TEST(RepositoryContractTest, ListsTheRatesOfACurrencyNewestFirst) {
  auto& rates = this->repos_.rates;
  const ExchangeRate first = UsdRate(Date(2026, 12, 1), 108'000'000);
  const ExchangeRate second = UsdRate(Date(2026, 12, 4), 108'010'000);
  ASSERT_TRUE(rates.Put(first));
  ASSERT_TRUE(rates.Put(second));

  EXPECT_EQ(rates.List(kUsd), (std::vector<ExchangeRate>{second, first}));
  EXPECT_EQ(rates.List(kEur), std::vector<ExchangeRate>{});
}

// The foreign keys of exchange_rate; the fake mirrors them.
TYPED_TEST(RepositoryContractTest, StorageRejectsRatesOfUnknownCurrencies) {
  const CurrencyCode gbp("GBP");
  for (const auto& [currency, quote] :
       {std::pair{gbp, kUsd}, std::pair{kUsd, gbp}}) {
    const Status status = this->repos_.rates.Put(
        ExchangeRate::Create({
                                 .currency = currency,
                                 .quote = quote,
                                 .date = Date(2026, 12, 1),
                                 .value = 127'000'000,
                             })
            .value());

    ASSERT_FALSE(status.has_value());
    EXPECT_EQ(status.error().code, ErrorCode::kStorage);
  }
}

// --- Settings
// -----------------------------------------------------------------

TYPED_TEST(RepositoryContractTest, ASettingNeverSetIsEmpty) {
  EXPECT_EQ(this->repos_.settings.Get("display_currency").value(),
            std::optional<std::string>());
}

TYPED_TEST(RepositoryContractTest, StoresAndReplacesSettings) {
  auto& settings = this->repos_.settings;
  ASSERT_TRUE(settings.Set("display_currency", "EUR"));
  ASSERT_TRUE(settings.Set("note", "Курс ЦБ"));
  ASSERT_TRUE(settings.Set("display_currency", "RUB"));

  EXPECT_EQ(settings.Get("display_currency").value(),
            std::optional<std::string>("RUB"));
  EXPECT_EQ(settings.Get("note").value(),
            std::optional<std::string>("Курс ЦБ"));
}

// --- Labels (ADR-0024)
// ---------------------------------------------------------------

TYPED_TEST(RepositoryContractTest, StoresLabels) {
  auto& labels = this->repos_.labels;
  const Label rome = this->AddLabel("Rome");
  const Label paris = this->AddLabel("Paris");

  EXPECT_NE(rome.id, paris.id);
  EXPECT_EQ(rome.name, "Rome");
  EXPECT_FALSE(rome.archived);
  EXPECT_EQ(labels.Get(rome.id), rome);
  EXPECT_EQ(labels.GetByName("Paris"), paris);
  // Ordered by name.
  EXPECT_EQ(labels.List(), (std::vector<Label>{paris, rome}));
  EXPECT_EQ(labels.Get(LabelId(999)).error().code, ErrorCode::kNotFound);
  EXPECT_EQ(labels.GetByName("rome").error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, StorageRejectsDuplicateLabelNames) {
  auto& labels = this->repos_.labels;
  const Label rome = this->AddLabel("Rome");
  const Label paris = this->AddLabel("Paris");

  EXPECT_EQ(labels.Add("Rome").error().code, ErrorCode::kStorage);
  EXPECT_EQ(labels.Rename(paris.id, "Rome").error().code, ErrorCode::kStorage);
  ASSERT_TRUE(labels.Rename(rome.id, "Roma"));
  EXPECT_EQ(labels.Get(rome.id)->name, "Roma");
  EXPECT_EQ(labels.Rename(LabelId(999), "X").error().code,
            ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, ArchivesALabel) {
  auto& labels = this->repos_.labels;
  const Label rome = this->AddLabel("Rome");

  ASSERT_TRUE(labels.SetArchived(rome.id, true));
  EXPECT_TRUE(labels.Get(rome.id)->archived);
  ASSERT_TRUE(labels.SetArchived(rome.id, false));
  EXPECT_FALSE(labels.Get(rome.id)->archived);
  EXPECT_EQ(labels.SetArchived(LabelId(999), true).error().code,
            ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest, StoresTheLabelsOfAnOperation) {
  const Account card = this->AddAccount("Card EUR");
  const Account cash = this->AddAccount("Cash EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Label rome = this->AddLabel("Rome");
  const Label trip = this->AddLabel("Trip");
  auto& operations = this->repos_.operations;
  OperationDraft lunch = OperationDraft::Expense(Date(2026, 8, 3), card.id,
                                                 food.id, Eur(1250), "lunch")
                             .value();
  lunch.SetLabels({trip.id, rome.id});
  OperationDraft atm =
      OperationDraft::Transfer(Date(2026, 8, 4), card.id, Eur(5000), cash.id,
                               Eur(5000), "")
          .value();
  atm.SetLabels({trip.id});
  const OperationDraft plain =
      OperationDraft::Expense(Date(2026, 8, 5), card.id, food.id, Eur(300), "")
          .value();

  const Result<Operation> added = operations.Add(lunch);
  ASSERT_TRUE(added.has_value()) << added.error().message;
  ASSERT_TRUE(operations.Add(atm).has_value());
  ASSERT_TRUE(operations.Add(plain).has_value());

  EXPECT_EQ(added->draft, lunch);
  EXPECT_EQ(operations.Get(added->id)->draft, lunch);
  EXPECT_EQ(operations.Get(added->id)->draft.labels(),
            (std::vector<LabelId>{rome.id, trip.id}));
  // List loads the labels of every operation.
  const Result<std::vector<Operation>> listed = operations.List({});
  ASSERT_TRUE(listed.has_value()) << listed.error().message;
  ASSERT_EQ(listed->size(), 3U);
  EXPECT_EQ(listed->at(0).draft, lunch);
  EXPECT_EQ(listed->at(1).draft, atm);
  EXPECT_EQ(listed->at(2).draft, plain);
  EXPECT_EQ(this->repos_.labels.CountOperations(trip.id), 2);
  EXPECT_EQ(this->repos_.labels.CountOperations(rome.id), 1);
  EXPECT_EQ(this->repos_.labels.CountOperations(LabelId(999)), 0);
}

TYPED_TEST(RepositoryContractTest, ReplacesTheLabelsWithTheOperation) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Label rome = this->AddLabel("Rome");
  const Label trip = this->AddLabel("Trip");
  auto& operations = this->repos_.operations;
  OperationDraft draft =
      OperationDraft::Expense(Date(2026, 8, 3), card.id, food.id, Eur(1250), "")
          .value();
  draft.SetLabels({rome.id});
  const Operation added = operations.Add(draft).value();

  draft.SetLabels({trip.id});
  ASSERT_TRUE(operations.Replace(added.id, draft).has_value());

  EXPECT_EQ(operations.Get(added.id)->draft.labels(),
            std::vector<LabelId>{trip.id});
  EXPECT_EQ(this->repos_.labels.CountOperations(rome.id), 0);
  draft.SetLabels({});
  ASSERT_TRUE(operations.Replace(added.id, draft).has_value());
  EXPECT_TRUE(operations.Get(added.id)->draft.labels().empty());
}

TYPED_TEST(RepositoryContractTest, StorageRejectsAnUnknownLabel) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Label rome = this->AddLabel("Rome");
  auto& operations = this->repos_.operations;
  OperationDraft draft =
      OperationDraft::Expense(Date(2026, 8, 3), card.id, food.id, Eur(1250), "")
          .value();
  draft.SetLabels({rome.id});
  const Operation added = operations.Add(draft).value();
  draft.SetLabels({rome.id, LabelId(999)});

  const Result<Operation> stored = operations.Add(draft);
  const Result<Operation> replaced = operations.Replace(added.id, draft);

  ASSERT_FALSE(stored.has_value());
  EXPECT_EQ(stored.error().code, ErrorCode::kStorage);
  ASSERT_FALSE(replaced.has_value());
  EXPECT_EQ(replaced.error().code, ErrorCode::kStorage);
  // Nothing of either is left: the old operation stays as it was.
  EXPECT_EQ(operations.List({}), std::vector<Operation>{added});
}

TYPED_TEST(RepositoryContractTest, DeletesOnlyALabelThatNoOperationHas) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Label rome = this->AddLabel("Rome");
  auto& labels = this->repos_.labels;
  auto& operations = this->repos_.operations;
  OperationDraft draft =
      OperationDraft::Expense(Date(2026, 8, 3), card.id, food.id, Eur(1250), "")
          .value();
  draft.SetLabels({rome.id});
  const Operation added = operations.Add(draft).value();

  EXPECT_EQ(labels.Delete(rome.id).error().code, ErrorCode::kStorage);
  EXPECT_TRUE(labels.Get(rome.id).has_value());

  // Deleting the operation removes its links; then the label can go.
  ASSERT_TRUE(operations.Delete(added.id));
  EXPECT_EQ(labels.CountOperations(rome.id), 0);
  ASSERT_TRUE(labels.Delete(rome.id));
  EXPECT_EQ(labels.Get(rome.id).error().code, ErrorCode::kNotFound);
  EXPECT_EQ(labels.Delete(rome.id).error().code, ErrorCode::kNotFound);
}

TYPED_TEST(RepositoryContractTest,
           ARefundKeepsItsLabelsWhenItFollowsACategory) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Category travel = this->AddCategory("Travel", CategoryKind::kExpense);
  const Label rome = this->AddLabel("Rome");
  auto& operations = this->repos_.operations;
  const Operation ticket =
      operations
          .Add(OperationDraft::Expense(Date(2026, 8, 1), card.id, food.id,
                                       Eur(9000), "ticket")
                   .value())
          .value();
  OperationDraft refund =
      OperationDraft::Refund(Date(2026, 8, 5), card.id, food.id, Eur(9000), "",
                             ticket.id)
          .value();
  refund.SetLabels({rome.id});
  const Operation returned = operations.Add(refund).value();

  ASSERT_TRUE(operations
                  .Replace(ticket.id, OperationDraft::Expense(
                                          Date(2026, 8, 1), card.id, travel.id,
                                          Eur(9000), "ticket")
                                          .value())
                  .has_value());

  const OperationDraft moved = operations.Get(returned.id)->draft;
  EXPECT_EQ(moved.movements().front().category_id, travel.id);
  EXPECT_EQ(moved.labels(), std::vector<LabelId>{rome.id});
}

TYPED_TEST(RepositoryContractTest, FiltersOperationsByLabel) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Label rome = this->AddLabel("Rome");
  const Label trip = this->AddLabel("Trip");
  auto& operations = this->repos_.operations;
  const auto add = [&](unsigned day, const std::vector<LabelId>& labels) {
    OperationDraft draft = OperationDraft::Expense(Date(2026, 8, day), card.id,
                                                   food.id, Eur(100), "")
                               .value();
    draft.SetLabels(labels);
    return operations.Add(draft).value();
  };
  const Operation first = add(1, {rome.id, trip.id});
  add(2, {trip.id});
  const Operation third = add(3, {rome.id});
  add(4, {});

  EXPECT_EQ(operations.List({.label_id = rome.id}),
            (std::vector<Operation>{first, third}));
  // Combined with the other filters.
  EXPECT_EQ(operations.List({.from = Date(2026, 8, 2), .label_id = rome.id}),
            std::vector<Operation>{third});
  EXPECT_EQ(operations.List({.label_id = LabelId(999)}),
            std::vector<Operation>{});
}

TYPED_TEST(RepositoryContractTest, RecentLabelsNewestFirstEachOnce) {
  const Account card = this->AddAccount("Card EUR");
  const Category food = this->AddCategory("Food", CategoryKind::kExpense);
  const Label rome = this->AddLabel("Rome");
  const Label trip = this->AddLabel("Trip");
  const Label paris = this->AddLabel("Paris");
  const Label old = this->AddLabel("Old");
  auto& operations = this->repos_.operations;
  const auto add = [&](const std::vector<LabelId>& labels) {
    OperationDraft draft = OperationDraft::Expense(Date(2026, 8, 1), card.id,
                                                   food.id, Eur(100), "")
                               .value();
    draft.SetLabels(labels);
    ASSERT_TRUE(operations.Add(draft).has_value());
  };
  add({old.id});
  add({paris.id});
  add({rome.id, trip.id});
  add({});
  add({paris.id});
  ASSERT_TRUE(this->repos_.labels.SetArchived(old.id, true));

  // By the newest operation that has them; Rome and Trip share one, so by
  // id. The archived label is left out.
  EXPECT_EQ(operations.RecentLabels(10),
            (std::vector<LabelId>{paris.id, rome.id, trip.id}));
  EXPECT_EQ(operations.RecentLabels(2),
            (std::vector<LabelId>{paris.id, rome.id}));
  EXPECT_EQ(operations.RecentLabels(0), std::vector<LabelId>{});
}

}  // namespace
}  // namespace mymoney::core::test
