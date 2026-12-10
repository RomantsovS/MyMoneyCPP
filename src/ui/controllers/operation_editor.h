#ifndef MYMONEY_UI_CONTROLLERS_OPERATION_EDITOR_H_
#define MYMONEY_UI_CONTROLLERS_OPERATION_EDITOR_H_

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtGlobal>
#include <QtQmlIntegration>

#include "core/account.h"
#include "core/category.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/label.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/person.h"
#include "core/repositories/account_repository.h"
#include "core/repositories/category_repository.h"
#include "core/repositories/currency_repository.h"
#include "core/repositories/label_repository.h"
#include "core/repositories/operation_repository.h"
#include "core/repositories/person_repository.h"
#include "core/services/balance_service.h"
#include "core/services/conversion_service.h"
#include "core/services/debt_service.h"
#include "core/services/label_service.h"
#include "core/services/operation_service.h"
#include "core/services/refund_service.h"
#include "core/strong_id.h"
#include "core/transfer_amounts.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The state behind the operation form (ADR-0017): one form for an expense, an
// income, a transfer or a refund (ADR-0022). startNew() fills in the accounts
// of the latest operation of that type and today's date; startRefund() a
// refund of the expense being edited. QML binds to the properties and calls
// the choose...() and set...Date() functions; save() posts the operation
// through OperationService, which checks every rule again.
class OperationEditor : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  // "expense", "income", "transfer" or "refund" - the texts the CLI and the
  // database use. (A C++ enum would need names starting with an upper-case
  // letter to be usable in QML, which our naming rules do not allow.)
  Q_PROPERTY(QString type READ type WRITE setType NOTIFY changed FINAL)
  Q_PROPERTY(QString amountText READ amountText WRITE setAmountText NOTIFY
                 changed FINAL)
  // For a transfer between currencies (needsAmountIn) three linked fields
  // (ADR-0021): the amount, the amount the target receives and the rate; the
  // two edited last are kept, the third is calculated. The rate reads
  // "1 <currencyCode> = rate <toCurrencyCode>", or the other way round if
  // rateInverted; it starts as the market rate on the operation's date.
  Q_PROPERTY(QString amountInText READ amountInText WRITE setAmountInText NOTIFY
                 changed FINAL)
  Q_PROPERTY(bool needsAmountIn READ needsAmountIn NOTIFY changed FINAL)
  Q_PROPERTY(
      QString rateText READ rateText WRITE setRateText NOTIFY changed FINAL)
  Q_PROPERTY(bool rateInverted READ rateInverted NOTIFY changed FINAL)
  // "amount", "amountIn", "rate" or "" (none is calculated).
  Q_PROPERTY(QString calculatedField READ calculatedField NOTIFY changed FINAL)
  // The rate shown is the market rate (not typed, not calculated).
  Q_PROPERTY(bool isMarketRate READ isMarketRate NOTIFY changed FINAL)
  // The account (for a transfer: the source); -1 and empty texts if none.
  Q_PROPERTY(qint64 accountId READ accountId NOTIFY changed FINAL)
  Q_PROPERTY(QString accountName READ accountName NOTIFY changed FINAL)
  Q_PROPERTY(QString currencyCode READ currencyCode NOTIFY changed FINAL)
  // The target account of a transfer.
  Q_PROPERTY(qint64 toAccountId READ toAccountId NOTIFY changed FINAL)
  Q_PROPERTY(QString toAccountName READ toAccountName NOTIFY changed FINAL)
  Q_PROPERTY(QString toCurrencyCode READ toCurrencyCode NOTIFY changed FINAL)
  // The category of an expense or income; -1 and "" if none is chosen yet.
  Q_PROPERTY(qint64 categoryId READ categoryId NOTIFY changed FINAL)
  Q_PROPERTY(QString categoryName READ categoryName NOTIFY changed FINAL)
  // A refund of an expense (ADR-0022): "Refund of 'Train ticket', 5 Nov
  // 2026, 100.00 EUR"; empty for every other operation. Its category and
  // type are locked, and its account must be in the expense's currency.
  Q_PROPERTY(QString refundOfText READ refundOfText NOTIFY changed FINAL)
  Q_PROPERTY(bool isLinkedRefund READ isLinkedRefund NOTIFY changed FINAL)
  // The currency the account picker is limited to; empty: any.
  Q_PROPERTY(QString requiredCurrencyCode READ requiredCurrencyCode NOTIFY
                 changed FINAL)
  // A stored expense on an active account, without shares, is edited:
  // startRefund() works.
  Q_PROPERTY(bool canRefund READ canRefund NOTIFY changed FINAL)
  // A joint expense (ADR-0023): the people who share it, as maps
  // {personId, name, amountText}, in order; only an expense has shares.
  // sharesChanged is not emitted while a share's amount is typed, so the
  // form keeps its fields (and the focus).
  Q_PROPERTY(bool canShare READ canShare NOTIFY changed FINAL)
  Q_PROPERTY(QVariantList shares READ shares NOTIFY sharesChanged FINAL)
  // The active people not sharing yet, maps {personId, name}: "Split with…".
  Q_PROPERTY(
      QVariantList peopleToShare READ peopleToShare NOTIFY sharesChanged FINAL)
  // What is left for you: the amount minus the shares, e.g. "30.00"; empty
  // without shares or a readable amount.
  Q_PROPERTY(QString yourShareText READ yourShareText NOTIFY changed FINAL)
  // The shares add up to more than the amount: the form cannot be saved.
  Q_PROPERTY(bool sharesTooLarge READ sharesTooLarge NOTIFY changed FINAL)
  // Up to kRecentCategoryCount maps {categoryId, name}, newest first.
  Q_PROPERTY(
      QVariantList recentCategories READ recentCategories NOTIFY changed FINAL)
  // The date: shown with the device's locale, flagged when it is today or
  // yesterday, and as numbers for the calendar (month 1..12).
  Q_PROPERTY(QString dateText READ dateText NOTIFY changed FINAL)
  Q_PROPERTY(bool isToday READ isToday NOTIFY changed FINAL)
  Q_PROPERTY(bool isYesterday READ isYesterday NOTIFY changed FINAL)
  Q_PROPERTY(int year READ year NOTIFY changed FINAL)
  Q_PROPERTY(int month READ month NOTIFY changed FINAL)
  Q_PROPERTY(int day READ day NOTIFY changed FINAL)
  Q_PROPERTY(QString comment READ comment WRITE setComment NOTIFY changed FINAL)
  // The operation's labels (ADR-0024) as chips, maps {labelId, name,
  // archived}; labelId -1 is a new label, created by save().
  Q_PROPERTY(QVariantList labels READ labels NOTIFY labelsChanged FINAL)
  // Up to kRecentLabelCount active labels the operation does not have yet,
  // maps {labelId, name}, newest first. Nothing is pre-filled.
  Q_PROPERTY(
      QVariantList recentLabels READ recentLabels NOTIFY labelsChanged FINAL)
  // The "Add label" field and what it suggests: up to kLabelSuggestionCount
  // active labels the operation does not have whose name contains the text
  // (case ignored), maps {labelId, name}; then, if no label has exactly that
  // name, {labelId: -1, name} for "Create 'name'".
  Q_PROPERTY(QString labelText READ labelText WRITE setLabelText NOTIFY
                 labelTextChanged FINAL)
  Q_PROPERTY(QVariantList labelSuggestions READ labelSuggestions NOTIFY
                 labelTextChanged FINAL)
  // Why the typed name cannot be added: it is an archived label's.
  Q_PROPERTY(QString labelNote READ labelNote NOTIFY labelTextChanged FINAL)
  // Everything needed is filled in and the amounts can be read; the core
  // checks the rest on save().
  Q_PROPERTY(bool valid READ valid NOTIFY changed FINAL)
  // Empty unless the last save() failed.
  Q_PROPERTY(QString errorText READ errorText NOTIFY changed FINAL)
  // Empty unless the last save() or deleteOperation() stopped for a
  // warning: one line per account that would go below zero (ADR-0021) and
  // one for an expense whose refunds would be more than it (ADR-0022).
  Q_PROPERTY(QString warningText READ warningText NOTIFY changed FINAL)
  // An existing operation is edited (ADR-0019): its type is fixed, and it
  // can be deleted.
  Q_PROPERTY(bool isEditing READ isEditing NOTIFY changed FINAL)
  // After a successful save() or deleteOperation(): e.g. "Expense 12.50 EUR
  // saved".
  Q_PROPERTY(QString savedText READ savedText NOTIFY changed FINAL)

 public:
  static constexpr int kRecentCategoryCount = 6;
  static constexpr int kRecentLabelCount = 5;
  // Few enough to fit above the keyboard with the field (OperationForm.qml).
  static constexpr int kLabelSuggestionCount = 5;

  using TodayFunction = std::function<std::chrono::year_month_day()>;

  // The repositories and services the editor uses; not owned, they must
  // outlive it.
  struct Services {
    core::AccountRepository* accounts;
    core::CategoryRepository* categories;
    core::CurrencyRepository* currencies;
    core::OperationRepository* operations;
    core::OperationService* operation_service;
    core::BalanceService* balance_service;
    core::ConversionService* conversion_service;
    core::RefundService* refund_service;
    core::PersonRepository* persons;
    core::DebtService* debt_service;
    core::LabelRepository* labels;
    core::LabelService* label_service;
  };

  // `today` gives the current date (injected so tests are repeatable).
  OperationEditor(const Services& services, TodayFunction today,
                  QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static OperationEditor* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  [[nodiscard]] QString type() const;
  // Pre-fills the new type's accounts unless the user already chose one
  // (then a transfer only gets a second account if it needs one); the
  // category is cleared and the recent categories follow the new type.
  // Unknown texts are ignored.
  void setType(const QString& type);
  [[nodiscard]] QString amountText() const;
  void setAmountText(const QString& text);
  [[nodiscard]] QString amountInText() const;
  void setAmountInText(const QString& text);
  [[nodiscard]] bool needsAmountIn() const;
  [[nodiscard]] QString rateText() const;
  void setRateText(const QString& text);
  [[nodiscard]] bool rateInverted() const {
    return linked_.has_value() && linked_->rate_inverted();
  }
  [[nodiscard]] QString calculatedField() const;
  [[nodiscard]] bool isMarketRate() const {
    return linked_.has_value() && linked_->IsMarketRate();
  }
  [[nodiscard]] qint64 accountId() const;
  [[nodiscard]] QString accountName() const;
  [[nodiscard]] QString currencyCode() const;
  [[nodiscard]] qint64 toAccountId() const;
  [[nodiscard]] QString toAccountName() const;
  [[nodiscard]] QString toCurrencyCode() const;
  [[nodiscard]] qint64 categoryId() const;
  [[nodiscard]] QString categoryName() const;
  [[nodiscard]] QString refundOfText() const;
  [[nodiscard]] bool isLinkedRefund() const { return refund_of_.has_value(); }
  [[nodiscard]] QString requiredCurrencyCode() const;
  [[nodiscard]] bool canRefund() const;
  [[nodiscard]] bool canShare() const;
  [[nodiscard]] QVariantList shares() const;
  [[nodiscard]] QVariantList peopleToShare() const;
  [[nodiscard]] QString yourShareText() const;
  [[nodiscard]] bool sharesTooLarge() const;
  [[nodiscard]] QVariantList recentCategories() const {
    return recent_categories_;
  }
  [[nodiscard]] QString dateText() const;
  [[nodiscard]] bool isToday() const { return date_ == today_(); }
  [[nodiscard]] bool isYesterday() const;
  [[nodiscard]] int year() const;
  [[nodiscard]] int month() const;
  [[nodiscard]] int day() const;
  [[nodiscard]] QString comment() const { return comment_; }
  void setComment(const QString& comment);
  [[nodiscard]] QVariantList labels() const;
  [[nodiscard]] QVariantList recentLabels() const { return recent_labels_; }
  [[nodiscard]] QString labelText() const { return label_text_; }
  void setLabelText(const QString& text);
  [[nodiscard]] QVariantList labelSuggestions() const;
  [[nodiscard]] QString labelNote() const;
  [[nodiscard]] bool valid() const;
  [[nodiscard]] QString errorText() const { return error_text_; }
  [[nodiscard]] QString warningText() const { return warning_text_; }
  [[nodiscard]] QString savedText() const { return saved_text_; }
  [[nodiscard]] bool isEditing() const { return operation_id_.has_value(); }

  // An empty expense with the pre-filled account and today's date.
  Q_INVOKABLE void startNew();
  // The form for an existing operation (ADR-0019); false (and errorText) if
  // it cannot be loaded.
  Q_INVOKABLE bool load(qint64 operation_id);
  // A new refund of the stored expense being edited (ADR-0022): its account,
  // category and labels (ADR-0024), the amount not refunded yet, today. False
  // (and errorText) unless canRefund.
  Q_INVOKABLE bool startRefund();
  // The account, the target account of a transfer, the category. Unknown
  // ids are ignored (the pickers only offer existing ones), and so are
  // accounts in another currency and every category for a linked refund.
  Q_INVOKABLE void chooseAccount(qint64 account_id);
  Q_INVOKABLE void chooseToAccount(qint64 account_id);
  Q_INVOKABLE void chooseCategory(qint64 category_id);
  // A person as a side of a transfer (ADR-0023): their debt account in the
  // other side's currency, created if they have none in it yet.
  Q_INVOKABLE void choosePerson(qint64 person_id);
  Q_INVOKABLE void chooseToPerson(qint64 person_id);
  // The shares of a joint expense (ADR-0023). addShare() adds an active
  // person with an empty amount; the others ignore an index out of range.
  Q_INVOKABLE void addShare(qint64 person_id);
  Q_INVOKABLE void removeShare(int index);
  Q_INVOKABLE void setShareAmount(int index, const QString& text);
  // Divides the amount equally between you and the people sharing it: they
  // get it rounded down to the minor unit, the rest is yours.
  Q_INVOKABLE void splitEqually();
  // The labels (ADR-0024). addLabel() adds an active label from the
  // catalogue (a suggestion or a recent label) and clears labelText; unknown,
  // archived and present ones are ignored. acceptLabelText() (Enter, or the
  // "Create" suggestion) adds the active label named exactly labelText, or a
  // new label of that name if no label has it, and clears labelText.
  // removeLabel() ignores an index out of range.
  Q_INVOKABLE void addLabel(qint64 label_id);
  Q_INVOKABLE void acceptLabelText();
  Q_INVOKABLE void removeLabel(int index);
  Q_INVOKABLE void setToday();
  Q_INVOKABLE void setYesterday();
  // From the calendar, as numbers (month 1..12): a JavaScript Date would be a
  // time in a time zone. An invalid date is ignored.
  Q_INVOKABLE void setDate(int year, int month, int day);
  // Shows the rate the other way round; the amounts stay.
  Q_INVOKABLE void flipRate();
  // Posts the operation, or updates the one being edited; the new labels
  // are created first (ADR-0024). True, savedText and saved() on success; false
  // and errorText otherwise. Unless `confirmed`, it first checks the balances
  // (ADR-0021) and the refunds (ADR-0022): on a warning it saves nothing and
  // returns false with warningText, and the form asks the user to confirm.
  Q_INVOKABLE bool save(bool confirmed = false);
  // Deletes the operation being edited. True, savedText and saved() on
  // success; false and errorText otherwise. The balance check as in save().
  Q_INVOKABLE bool deleteOperation(bool confirmed = false);

 signals:
  void changed();
  void sharesChanged();
  void labelsChanged();
  void labelTextChanged();
  void saved();

 private:
  // An account with its currency's number of decimal places, which the
  // amount text is read with.
  struct ChosenAccount {
    core::Account account;
    int minor_digits;
    QString label;  // its name, or "Anna · EUR" for a person's account
  };

  // A label of the operation; no id: a new one, created on save().
  struct LabelChip {
    std::optional<core::LabelId> id;
    QString name;
    bool archived = false;
  };

  // One person sharing an expense, and their amount as typed.
  struct ShareRow {
    core::Person person;
    QString amount_text;
  };

  [[nodiscard]] std::optional<ChosenAccount> LoadAccount(
      core::AccountId id) const;
  // The first active account that is not `except`.
  [[nodiscard]] std::optional<ChosenAccount> FirstActiveAccount(
      std::optional<core::AccountId> except) const;
  // The accounts of the latest operation of the current type, if they are
  // still active; otherwise the first active account(s).
  void ApplyDefaultAccounts();
  // A transfer's target: kept if set and different from the source,
  // otherwise the first other active account.
  void FillToAccount();
  void LoadRecentCategories();
  // Reads the label catalogue again (startNew(), load()).
  void LoadLabelCatalogue();
  // The chips of stored labels, in name order (case ignored).
  [[nodiscard]] std::vector<LabelChip> LabelChips(
      const std::vector<core::LabelId>& ids) const;
  // The label of the catalogue with this id, if any.
  [[nodiscard]] const core::Label* FindLabel(core::LabelId id) const;
  [[nodiscard]] bool HasLabel(core::LabelId id) const;
  // After the chips changed: the recent labels, then both signals.
  void LabelsUpdated();
  // Creates the new labels; the ids of all the chips.
  [[nodiscard]] core::Result<std::vector<core::LabelId>> CreateNewLabels();
  // Creates, keeps or drops the linked fields after the accounts or the type
  // changed, and fetches the market rate for the date.
  void UpdateLinkedFields();
  [[nodiscard]] core::Result<core::OperationDraft> BuildDraft() const;
  // The shares as the core takes them: each person's debt account in the
  // payer's currency, created if needed.
  [[nodiscard]] core::Result<std::vector<core::Share>> BuildShares(
      const ChosenAccount& payer) const;
  // The minor units of the amount and of the shares, if all can be read.
  [[nodiscard]] std::optional<std::int64_t> AmountMinorUnits() const;
  [[nodiscard]] std::optional<std::int64_t> SharesMinorUnits() const;
  // The person's debt account in `currency` as a ChosenAccount.
  [[nodiscard]] std::optional<ChosenAccount> PersonAccount(
      qint64 person_id, core::CurrencyCode currency) const;
  // Reads the shares of a stored joint expense into shares_.
  void LoadShares(const core::OperationDraft& draft, int minor_digits);
  // The amount of a stored operation for a message, e.g. "12.50 EUR".
  [[nodiscard]] QString AmountText(const core::Operation& operation) const;
  // The warning lines of saving `draft` (ADR-0021, ADR-0022).
  [[nodiscard]] core::Result<QStringList> SaveWarnings(
      const core::OperationDraft& draft) const;
  [[nodiscard]] QStringList BalanceWarningLines(
      const std::vector<core::BalanceWarning>& warnings) const;
  [[nodiscard]] QString RefundWarningLine(
      const core::RefundWarning& warning) const;
  // Sets warningText if `lines` holds any, errorText if the check failed;
  // true if the change may go ahead without asking.
  bool AcceptWarnings(const core::Result<QStringList>& lines);
  // "'Train ticket'" (its comment) or "'Food'" (its category), for messages.
  [[nodiscard]] QString ExpenseLabel(const core::Operation& expense) const;
  // An amount as the user reads it, e.g. "12.50 EUR".
  [[nodiscard]] QString MoneyText(const core::Money& money) const;

  Services services_;
  TodayFunction today_;

  core::OperationType type_ = core::OperationType::kExpense;
  // The amount when the fields are not linked.
  QString amount_text_;
  // The linked fields of a transfer between currencies, and their currencies
  // (source, target).
  std::optional<core::TransferAmounts> linked_;
  std::optional<std::pair<core::CurrencyCode, core::CurrencyCode>>
      linked_currencies_;
  std::optional<ChosenAccount> account_;
  std::optional<ChosenAccount> to_account_;
  std::optional<core::Category> category_;
  std::vector<ShareRow> shares_;
  QVariantList recent_categories_;
  std::vector<core::Label> label_catalogue_;  // every label, by name
  std::vector<LabelChip> labels_;
  QVariantList recent_labels_;
  QString label_text_;
  std::chrono::year_month_day date_{};  // set to today by the constructor
  bool accounts_chosen_ = false;  // the user picked an account in this form
  std::optional<core::OperationId> operation_id_;  // the one being edited
  // The expense of a linked refund (ADR-0022), as stored.
  std::optional<core::Operation> refund_of_;
  QString comment_;
  QString error_text_;
  QString warning_text_;
  QString saved_text_;
};

// The minor units of a positive amount typed for an account with
// `minor_digits` decimal places, or nullopt if the text is not one.
[[nodiscard]] std::optional<std::int64_t> ParsePositiveAmount(
    const QString& text, int minor_digits);

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_CONTROLLERS_OPERATION_EDITOR_H_
