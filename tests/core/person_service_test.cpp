#include "core/services/person_service.h"

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/error.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/services_test_base.h"
#include "core/strong_id.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

class PersonServiceTest : public ServicesTestBase {
 protected:
  // Moves `amount` from `from` to `to` on 1 Dec 2026.
  void Transfer(const Account& from, const Account& to, Money amount) {
    ASSERT_TRUE(operation_service_
                    .Post(OperationDraft::Transfer(Date(2026, 12, 1), from.id,
                                                   amount, to.id, amount, "")
                              .value())
                    .has_value());
  }
};

TEST_F(PersonServiceTest, CreatesAPerson) {
  const Result<Person> anna = person_service_.Create("Anna");

  ASSERT_TRUE(anna.has_value()) << anna.error().message;
  EXPECT_EQ(anna->name, "Anna");
  EXPECT_FALSE(anna->archived);
  EXPECT_EQ(persons_.Get(anna->id), anna);
}

TEST_F(PersonServiceTest, RejectsBlankAndDuplicateNames) {
  ASSERT_TRUE(person_service_.Create("Anna").has_value());

  EXPECT_EQ(person_service_.Create(" ").error().code,
            ErrorCode::kInvalidArgument);
  EXPECT_EQ(person_service_.Create("Anna").error().code,
            ErrorCode::kRuleViolation);
}

TEST_F(PersonServiceTest, RenamesAPerson) {
  const Person anna = person_service_.Create("Anna").value();
  ASSERT_TRUE(person_service_.Create("Boris").has_value());

  const Result<Person> renamed = person_service_.Rename(anna.id, "Anya");

  ASSERT_TRUE(renamed.has_value()) << renamed.error().message;
  EXPECT_EQ(renamed->name, "Anya");
  EXPECT_EQ(persons_.Get(anna.id)->name, "Anya");
  // The same name again is fine; a blank or taken one is not.
  EXPECT_TRUE(person_service_.Rename(anna.id, "Anya").has_value());
  EXPECT_EQ(person_service_.Rename(anna.id, "").error().code,
            ErrorCode::kInvalidArgument);
  EXPECT_EQ(person_service_.Rename(anna.id, "Boris").error().code,
            ErrorCode::kRuleViolation);
  EXPECT_EQ(person_service_.Rename(PersonId(999), "X").error().code,
            ErrorCode::kNotFound);
}

TEST_F(PersonServiceTest, ArchivesAPersonWhoseDebtsAreSettled) {
  const Account card = AddAccount("Card");
  const Person anna = person_service_.Create("Anna").value();
  const Account debt = debt_service_.DebtAccount(anna.id, kEur).value();
  Transfer(card, debt, Eur(5000));  // lent 50.00
  Transfer(debt, card, Eur(5000));  // paid back

  ASSERT_TRUE(person_service_.Archive(anna.id));

  EXPECT_TRUE(persons_.Get(anna.id)->archived);
  EXPECT_TRUE(accounts_.Get(debt.id)->archived);

  ASSERT_TRUE(person_service_.Unarchive(anna.id));

  EXPECT_FALSE(persons_.Get(anna.id)->archived);
  EXPECT_FALSE(accounts_.Get(debt.id)->archived);
}

TEST_F(PersonServiceTest, KeepsAPersonWithADebt) {
  const Account card = AddAccount("Card");
  const Person anna = person_service_.Create("Anna").value();
  const Account eur = debt_service_.DebtAccount(anna.id, kEur).value();
  ASSERT_TRUE(debt_service_.DebtAccount(anna.id, kUsd).has_value());
  Transfer(card, eur, Eur(5000));

  const Status archived = person_service_.Archive(anna.id);

  ASSERT_FALSE(archived.has_value());
  EXPECT_EQ(archived.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(archived.error().message,
            "'Anna' still has a debt in EUR; settle it before archiving");
  EXPECT_FALSE(persons_.Get(anna.id)->archived);
  EXPECT_FALSE(accounts_.Get(eur.id)->archived);
}

TEST_F(PersonServiceTest, ArchivingAnUnknownPersonIsNotFound) {
  EXPECT_EQ(person_service_.Archive(PersonId(999)).error().code,
            ErrorCode::kNotFound);
  EXPECT_EQ(person_service_.Unarchive(PersonId(999)).error().code,
            ErrorCode::kNotFound);
}

}  // namespace
}  // namespace mymoney::core::test
