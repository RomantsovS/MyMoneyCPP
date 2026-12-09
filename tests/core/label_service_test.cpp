#include "core/services/label_service.h"

#include <vector>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/error.h"
#include "core/label.h"
#include "core/operation.h"
#include "core/services_test_base.h"
#include "core/strong_id.h"
#include "core/test_util.h"

namespace mymoney::core::test {
namespace {

class LabelServiceTest : public ServicesTestBase {
 protected:
  // Stores an expense with these labels.
  void AddExpenseWith(const std::vector<LabelId>& labels) {
    OperationDraft draft = OperationDraft::Expense(Date(2026, 8, 3), card_.id,
                                                   food_.id, Eur(1250), "")
                               .value();
    draft.SetLabels(labels);
    ASSERT_TRUE(operations_.Add(draft).has_value());
  }

  Account card_ = AddAccount("Card");
  Category food_ = AddCategory("Food", CategoryKind::kExpense);
};

TEST_F(LabelServiceTest, CreatesALabelWithATrimmedName) {
  const Result<Label> rome = label_service_.Create("  Rome 2027 ");

  ASSERT_TRUE(rome.has_value()) << rome.error().message;
  EXPECT_EQ(rome->name, "Rome 2027");
  EXPECT_FALSE(rome->archived);
  EXPECT_EQ(labels_.Get(rome->id), rome);
}

TEST_F(LabelServiceTest, RejectsBlankAndDuplicateNames) {
  ASSERT_TRUE(label_service_.Create("Rome").has_value());

  EXPECT_EQ(label_service_.Create(" \t").error().code,
            ErrorCode::kInvalidArgument);
  EXPECT_EQ(label_service_.Create("Rome").error().code,
            ErrorCode::kRuleViolation);
  // Trimmed first: "Rome " is the same label.
  EXPECT_EQ(label_service_.Create("Rome ").error().code,
            ErrorCode::kRuleViolation);
  // Case matters, like for account names.
  EXPECT_TRUE(label_service_.Create("rome").has_value());
}

TEST_F(LabelServiceTest, RenamesALabel) {
  const Label rome = label_service_.Create("Rome").value();
  ASSERT_TRUE(label_service_.Create("Paris").has_value());

  const Result<Label> renamed = label_service_.Rename(rome.id, " Roma ");

  ASSERT_TRUE(renamed.has_value()) << renamed.error().message;
  EXPECT_EQ(renamed->name, "Roma");
  EXPECT_EQ(labels_.Get(rome.id)->name, "Roma");
  // The same name again is fine; a blank or taken one is not.
  EXPECT_TRUE(label_service_.Rename(rome.id, "Roma").has_value());
  EXPECT_EQ(label_service_.Rename(rome.id, "").error().code,
            ErrorCode::kInvalidArgument);
  EXPECT_EQ(label_service_.Rename(rome.id, "Paris").error().code,
            ErrorCode::kRuleViolation);
  EXPECT_EQ(label_service_.Rename(LabelId(999), "X").error().code,
            ErrorCode::kNotFound);
}

TEST_F(LabelServiceTest, ArchivesAndRestoresALabel) {
  const Label rome = label_service_.Create("Rome").value();

  ASSERT_TRUE(label_service_.Archive(rome.id));
  EXPECT_TRUE(labels_.Get(rome.id)->archived);
  ASSERT_TRUE(label_service_.Unarchive(rome.id));
  EXPECT_FALSE(labels_.Get(rome.id)->archived);
  EXPECT_EQ(label_service_.Archive(LabelId(999)).error().code,
            ErrorCode::kNotFound);
}

TEST_F(LabelServiceTest, DeletesAnUnusedLabel) {
  const Label rome = label_service_.Create("Rome").value();

  ASSERT_TRUE(label_service_.Delete(rome.id));

  EXPECT_EQ(labels_.Get(rome.id).error().code, ErrorCode::kNotFound);
  EXPECT_EQ(label_service_.Delete(rome.id).error().code, ErrorCode::kNotFound);
}

TEST_F(LabelServiceTest, RefusesToDeleteALabelThatOperationsHave) {
  const Label rome = label_service_.Create("Rome").value();
  const Label trip = label_service_.Create("Trip").value();
  AddExpenseWith({rome.id});
  AddExpenseWith({rome.id, trip.id});
  AddExpenseWith({trip.id});

  const Status deleted = label_service_.Delete(rome.id);

  ASSERT_FALSE(deleted.has_value());
  EXPECT_EQ(deleted.error().code, ErrorCode::kRuleViolation);
  EXPECT_EQ(deleted.error().message,
            "label 'Rome' is used by 2 operations; archive it instead");
  EXPECT_TRUE(labels_.Get(rome.id).has_value());
}

TEST_F(LabelServiceTest, SaysOneOperationInTheSingular) {
  const Label rome = label_service_.Create("Rome").value();
  AddExpenseWith({rome.id});

  EXPECT_EQ(label_service_.Delete(rome.id).error().message,
            "label 'Rome' is used by 1 operation; archive it instead");
}

}  // namespace
}  // namespace mymoney::core::test
