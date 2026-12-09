#include "core/services/debt_service.h"

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/person.h"
#include "core/services_test_base.h"
#include "core/strong_id.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

using DebtServiceTest = ServicesTestBase;

TEST_F(DebtServiceTest, CreatesADebtAccountWhenFirstNeeded) {
  const Person anna = person_service_.Create("Anna").value();

  const Result<Account> eur = debt_service_.DebtAccount(anna.id, kEur);

  ASSERT_TRUE(eur.has_value()) << eur.error().message;
  EXPECT_EQ(eur->person_id, anna.id);
  EXPECT_EQ(eur->currency, kEur);
  EXPECT_TRUE(eur->allow_negative);
  EXPECT_EQ(accounts_.GetDebtAccount(anna.id, kEur), eur);
}

TEST_F(DebtServiceTest, ReturnsTheExistingAccount) {
  const Person anna = person_service_.Create("Anna").value();
  const Account first = debt_service_.DebtAccount(anna.id, kEur).value();

  EXPECT_EQ(debt_service_.DebtAccount(anna.id, kEur), first);
  // Another currency is another account.
  EXPECT_NE(debt_service_.DebtAccount(anna.id, kUsd)->id, first.id);
  EXPECT_EQ(accounts_.ListDebtAccounts()->size(), 2U);
}

TEST_F(DebtServiceTest, RefusesAnArchivedPerson) {
  const Person anna = person_service_.Create("Anna").value();
  ASSERT_TRUE(person_service_.Archive(anna.id));

  const Result<Account> account = debt_service_.DebtAccount(anna.id, kEur);

  ASSERT_FALSE(account.has_value());
  EXPECT_EQ(account.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(account.error().message, "'Anna' is archived");
}

TEST_F(DebtServiceTest, UnknownPersonOrCurrencyIsNotFound) {
  const Person anna = person_service_.Create("Anna").value();

  EXPECT_EQ(debt_service_.DebtAccount(PersonId(999), kEur).error().code,
            ErrorCode::kNotFound);
  EXPECT_EQ(
      debt_service_.DebtAccount(anna.id, CurrencyCode("GBP")).error().code,
      ErrorCode::kNotFound);
  EXPECT_TRUE(accounts_.ListDebtAccounts()->empty());
}

}  // namespace
}  // namespace mymoney::core::test
