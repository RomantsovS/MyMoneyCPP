#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/category.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/strong_id.h"
#include "core/test_util.h"
#include "ui/controllers/label_editor.h"
#include "ui/controllers/operation_editor.h"
#include "ui/models/journal_model.h"
#include "ui/models/labels_model.h"
#include "ui/qt_print.h"
#include "ui/ui_test_base.h"

namespace mymoney::ui::test {
namespace {

// u"..."_s is a QString.
using Qt::Literals::StringLiterals::operator""_s;

using core::LabelId;
using core::OperationDraft;
using core::test::Date;
using core::test::Eur;
using core::test::kEur;

// The "name" of each map, e.g. of OperationEditor::labels().
QStringList Names(const QVariantList& maps) {
  QStringList names;
  for (const QVariant& map : maps) {
    names.append(map.toMap().value(u"name"_s).toString());
  }
  return names;
}

qint64 IdOf(const core::Label& label) { return label.id.value(); }

// The currency must exist before the fixture's account: a base class is
// constructed before the members of the class derived from it.
class WithEur : public UiTest {
 protected:
  WithEur() { AddCurrency(kEur); }
};

// Labels in the app (ADR-0024): the operation form, the journal, the Labels
// page and the label form. The card may go below zero, so saving never
// stops for a warning.
class LabelsUiTest : public WithEur {
 protected:
  core::Label AddLabel(std::string_view name) {
    return services_.label_service()->Create(name).value();
  }

  void Archive(const core::Label& label) {
    ASSERT_TRUE(services_.label_service()->Archive(label.id));
  }

  // An expense of 10.00 EUR on the card with these labels.
  core::Operation PostExpense(std::vector<LabelId> labels, int day = 20) {
    OperationDraft draft =
        OperationDraft::Expense(Date(2026, 10, static_cast<unsigned>(day)),
                                card_.id, food_.id, Eur(1000), "")
            .value();
    draft.SetLabels(std::move(labels));
    return services_.operation_service()->Post(draft).value();
  }

  [[nodiscard]] std::vector<LabelId> StoredLabels(core::OperationId id) {
    return services_.operations()->Get(id).value().draft.labels();
  }

  // A new expense on the card, ready to save.
  void StartExpense() {
    editor_.startNew();
    editor_.chooseAccount(card_.id.value());
    editor_.chooseCategory(food_.id.value());
    editor_.setAmountText(u"12.50"_s);
  }

  core::Account card_ = [this] {
    core::Account card = AddAccount("Card", kEur);
    EXPECT_TRUE(services_.account_service()->SetAllowNegative(card.id, true));
    return card;
  }();
  core::Category food_ = AddCategory("Food", core::CategoryKind::kExpense);

  OperationEditor editor_{
      {
          .accounts = services_.accounts(),
          .categories = services_.categories(),
          .currencies = services_.currencies(),
          .operations = services_.operations(),
          .operation_service = services_.operation_service(),
          .balance_service = services_.balance_service(),
          .conversion_service = services_.conversion_service(),
          .refund_service = services_.refund_service(),
          .persons = services_.persons(),
          .debt_service = services_.debt_service(),
          .labels = services_.labels(),
          .label_service = services_.label_service(),
      },
      [] { return Date(2026, 10, 25); }};
};

TEST_F(LabelsUiTest, ANewOperationOffersRecentLabelsButHasNone) {
  const core::Label trip = AddLabel("Trip");
  const core::Label rome = AddLabel("Rome");
  const core::Label old = AddLabel("Old");
  PostExpense({trip.id});
  PostExpense({rome.id, old.id});
  Archive(old);

  editor_.startNew();

  EXPECT_TRUE(editor_.labels().isEmpty());
  // Newest first, archived ones left out.
  EXPECT_EQ(Names(editor_.recentLabels()), (QStringList{u"Rome"_s, u"Trip"_s}));

  const QSignalSpy labels_changed(&editor_, &OperationEditor::labelsChanged);
  editor_.addLabel(IdOf(rome));

  EXPECT_EQ(Names(editor_.labels()), QStringList{u"Rome"_s});
  EXPECT_EQ(Names(editor_.recentLabels()), QStringList{u"Trip"_s});
  EXPECT_EQ(labels_changed.count(), 1);
  // An archived label is not added by id either.
  editor_.addLabel(IdOf(old));
  EXPECT_EQ(Names(editor_.labels()), QStringList{u"Rome"_s});
}

TEST_F(LabelsUiTest, SuggestsLabelsContainingTheTextInAnyCase) {
  AddLabel("Rome 2027");
  AddLabel("Roman holiday");
  AddLabel("Отпуск");
  const core::Label paris = AddLabel("Paris");
  editor_.startNew();

  editor_.setLabelText(u"rom"_s);
  // By name; the last one creates a label named exactly as typed.
  EXPECT_EQ(Names(editor_.labelSuggestions()),
            (QStringList{u"Roman holiday"_s, u"Rome 2027"_s, u"rom"_s}));
  EXPECT_EQ(editor_.labelSuggestions().last().toMap().value(u"labelId"_s),
            QVariant(qint64{-1}));

  // Any alphabet: done in C++, not with SQL LIKE.
  editor_.setLabelText(u"ОТП"_s);
  EXPECT_EQ(Names(editor_.labelSuggestions()),
            (QStringList{u"Отпуск"_s, u"ОТП"_s}));

  // A label has exactly that name: nothing to create.
  editor_.setLabelText(u" Paris "_s);
  EXPECT_EQ(Names(editor_.labelSuggestions()), QStringList{u"Paris"_s});

  // The operation's own labels are not suggested again.
  editor_.addLabel(IdOf(paris));
  EXPECT_TRUE(editor_.labelText().isEmpty());
  editor_.setLabelText(u"par"_s);
  EXPECT_EQ(Names(editor_.labelSuggestions()), QStringList{u"par"_s});

  editor_.setLabelText(u"  "_s);
  EXPECT_TRUE(editor_.labelSuggestions().isEmpty());
}

TEST_F(LabelsUiTest, CreatesNewLabelsWhenTheOperationIsSaved) {
  const core::Label trip = AddLabel("Trip");
  StartExpense();

  editor_.setLabelText(u"Rome 2027 "_s);
  editor_.acceptLabelText();
  // Enter on a name that is already a chip adds nothing.
  editor_.setLabelText(u"Rome 2027"_s);
  editor_.acceptLabelText();
  // Enter on an existing label's name adds that label.
  editor_.setLabelText(u"Trip"_s);
  editor_.acceptLabelText();

  EXPECT_EQ(Names(editor_.labels()), (QStringList{u"Rome 2027"_s, u"Trip"_s}));
  EXPECT_EQ(editor_.labels().first().toMap().value(u"labelId"_s),
            QVariant(qint64{-1}));
  EXPECT_TRUE(editor_.labelText().isEmpty());
  // Not created yet.
  EXPECT_FALSE(services_.labels()->GetByName("Rome 2027").has_value());

  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  const core::Label rome = services_.labels()->GetByName("Rome 2027").value();
  const core::Operation stored =
      services_.operations()->Latest(core::OperationType::kExpense).value();
  EXPECT_EQ(stored.draft.labels(), (std::vector{trip.id, rome.id}));
}

TEST_F(LabelsUiTest, AnArchivedLabelIsNotAddedAndTheFormSaysWhy) {
  const core::Label old = AddLabel("Old");
  Archive(old);
  StartExpense();

  editor_.setLabelText(u"Old"_s);

  EXPECT_TRUE(editor_.labelSuggestions().isEmpty());
  EXPECT_TRUE(editor_.labelNote().contains(u"archived"_s));
  editor_.acceptLabelText();
  EXPECT_TRUE(editor_.labels().isEmpty());

  editor_.setLabelText(u"Ol"_s);
  EXPECT_TRUE(editor_.labelNote().isEmpty());
}

TEST_F(LabelsUiTest, AnEditedOperationKeepsItsArchivedLabel) {
  const core::Label old = AddLabel("Old");
  const core::Label rome = AddLabel("rome");
  const core::Operation expense = PostExpense({old.id, rome.id});
  Archive(old);

  ASSERT_TRUE(editor_.load(expense.id.value()));

  // By name, case ignored, as the journal lists them.
  EXPECT_EQ(Names(editor_.labels()), (QStringList{u"Old"_s, u"rome"_s}));
  EXPECT_TRUE(editor_.labels().first().toMap().value(u"archived"_s).toBool());

  editor_.removeLabel(1);
  editor_.removeLabel(5);  // out of range: ignored
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();

  EXPECT_EQ(StoredLabels(expense.id), std::vector{old.id});
}

TEST_F(LabelsUiTest, ARefundStartsWithTheLabelsOfItsExpense) {
  const core::Label trip = AddLabel("Trip");
  const core::Label old = AddLabel("Old");
  const core::Operation expense = PostExpense({trip.id, old.id});
  Archive(old);
  ASSERT_TRUE(editor_.load(expense.id.value()));

  ASSERT_TRUE(editor_.startRefund());

  // Archived ones too (ADR-0024 amendment); they can be removed.
  EXPECT_EQ(Names(editor_.labels()), (QStringList{u"Old"_s, u"Trip"_s}));
  ASSERT_TRUE(editor_.save()) << editor_.errorText().toStdString();
  const core::Operation refund =
      services_.operations()->Latest(core::OperationType::kRefund).value();
  EXPECT_EQ(refund.draft.labels(), (std::vector{trip.id, old.id}));
}

TEST_F(LabelsUiTest, ANewLabelIsCreatedOnceWhenTheSaveFails) {
  const core::Operation expense = PostExpense({});
  ASSERT_TRUE(editor_.load(expense.id.value()));
  // Deleted meanwhile: the update fails after the label was created.
  ASSERT_TRUE(services_.operation_service()->Delete(expense.id));
  editor_.setLabelText(u"Fresh"_s);
  editor_.acceptLabelText();

  EXPECT_FALSE(editor_.save(/*confirmed=*/true));
  const QString first_error = editor_.errorText();
  // It stays, unused; the chip now refers to it.
  const core::Label fresh = services_.labels()->GetByName("Fresh").value();
  EXPECT_EQ(editor_.labels().first().toMap().value(u"labelId"_s),
            QVariant(IdOf(fresh)));

  EXPECT_FALSE(editor_.save(/*confirmed=*/true));
  EXPECT_EQ(editor_.errorText(), first_error);
  EXPECT_EQ(services_.labels()->List().value().size(), 1U);
}

// The journal of October 2026.
class LabelsJournalTest : public LabelsUiTest {
 protected:
  JournalModel journal_{services_.accounts(),
                        services_.categories(),
                        services_.currencies(),
                        services_.operations(),
                        services_.persons(),
                        services_.labels(),
                        [] { return Date(2026, 10, 25); }};
  QAbstractItemModelTester tester_{
      &journal_, QAbstractItemModelTester::FailureReportingMode::Warning};
};

TEST_F(LabelsJournalTest, ShowsTheLabelsAndOffersEveryLabel) {
  const core::Label trip = AddLabel("Trip");
  const core::Label rome = AddLabel("Rome");
  const core::Label old = AddLabel("Old");
  PostExpense({trip.id, rome.id}, 20);
  PostExpense({}, 21);
  Archive(old);

  journal_.reload();

  ASSERT_EQ(journal_.rowCount({}), 2);
  // Newest first; the labels by name.
  EXPECT_EQ(journal_.data(journal_.index(0), JournalModel::kLabelsRole),
            QVariant(QString()));
  EXPECT_EQ(journal_.data(journal_.index(1), JournalModel::kLabelsRole),
            QVariant(u"Rome, Trip"_s));
  // Archived labels too: their operations are still found.
  EXPECT_EQ(Names(journal_.labelChoices()),
            (QStringList{u"Any label"_s, u"Old"_s, u"Rome"_s, u"Trip"_s}));
}

TEST_F(LabelsJournalTest, FiltersByOneLabel) {
  const core::Label rome = AddLabel("Rome");
  const core::Label unused = AddLabel("Unused");
  PostExpense({rome.id}, 20);
  PostExpense({}, 21);
  journal_.reload();

  journal_.setLabelId(IdOf(rome));
  EXPECT_EQ(journal_.rowCount({}), 1);
  EXPECT_EQ(journal_.labelName(), u"Rome"_s);

  // A deleted label no longer filters.
  journal_.setLabelId(IdOf(unused));
  EXPECT_EQ(journal_.rowCount({}), 0);
  ASSERT_TRUE(services_.label_service()->Delete(unused.id));
  journal_.reload();
  EXPECT_EQ(journal_.labelId(), -1);
  EXPECT_EQ(journal_.rowCount({}), 2);
}

TEST_F(LabelsUiTest, TheLabelsPageCountsOperations) {
  const core::Label rome = AddLabel("Rome");
  const core::Label trip = AddLabel("Trip");
  AddLabel("Unused");
  const core::Label old = AddLabel("Old");
  PostExpense({rome.id, trip.id});
  PostExpense({rome.id, old.id});
  Archive(old);
  LabelsModel model(services_.labels());
  const QAbstractItemModelTester tester(
      &model, QAbstractItemModelTester::FailureReportingMode::Warning);

  model.reload();

  const auto texts = [&](int role) {
    QStringList all;
    for (int row = 0; row < model.rowCount({}); ++row) {
      all.append(model.data(model.index(row), role).toString());
    }
    return all;
  };
  EXPECT_EQ(texts(LabelsModel::kNameRole),
            (QStringList{u"Rome"_s, u"Trip"_s, u"Unused"_s}));
  EXPECT_EQ(
      texts(LabelsModel::kCountTextRole),
      (QStringList{u"2 operations"_s, u"1 operation"_s, u"No operations"_s}));

  model.setShowArchived(true);
  EXPECT_EQ(texts(LabelsModel::kNameRole),
            (QStringList{u"Old"_s, u"Rome"_s, u"Trip"_s, u"Unused"_s}));
  EXPECT_TRUE(model.data(model.index(0), LabelsModel::kArchivedRole).toBool());
}

TEST_F(LabelsUiTest, TheLabelFormAddsRenamesArchivesAndDeletes) {
  const core::Label trip = AddLabel("Trip");
  PostExpense({trip.id});
  LabelEditor editor(services_.labels(), services_.label_service());
  const QSignalSpy saved(&editor, &LabelEditor::saved);

  editor.startNew();
  editor.setName(u" Rome "_s);
  ASSERT_TRUE(editor.save()) << editor.errorText().toStdString();
  const core::Label rome = services_.labels()->GetByName("Rome").value();

  ASSERT_TRUE(editor.load(IdOf(rome)));
  EXPECT_EQ(editor.countText(), u"No operations"_s);
  EXPECT_TRUE(editor.canDelete());
  editor.setName(u"Roma"_s);
  editor.setArchived(true);
  ASSERT_TRUE(editor.save()) << editor.errorText().toStdString();
  const core::Label roma = services_.labels()->Get(rome.id).value();
  EXPECT_EQ(roma.name, "Roma");
  EXPECT_TRUE(roma.archived);

  // A used label: archived, not deleted.
  ASSERT_TRUE(editor.load(IdOf(trip)));
  EXPECT_EQ(editor.countText(), u"1 operation"_s);
  EXPECT_FALSE(editor.canDelete());
  EXPECT_FALSE(editor.deleteLabel());
  EXPECT_TRUE(editor.errorText().contains(u"archive it instead"_s));

  ASSERT_TRUE(editor.load(IdOf(rome)));
  ASSERT_TRUE(editor.deleteLabel()) << editor.errorText().toStdString();
  EXPECT_FALSE(services_.labels()->Get(rome.id).has_value());
  EXPECT_EQ(saved.count(), 3);

  // Names stay unique.
  editor.startNew();
  editor.setName(u"Trip"_s);
  EXPECT_FALSE(editor.save());
  EXPECT_FALSE(editor.errorText().isEmpty());
}

}  // namespace
}  // namespace mymoney::ui::test
