#include "importer/document_import.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/account.h"
#include "core/amount_text.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/money.h"
#include "core/operation.h"
#include "core/strong_id.h"
#include "importer/catalogue_import.h"
#include "importer/document_plan.h"
#include "importer/one_c_backup.h"

namespace mymoney::importer {
namespace {

// OneCAmount has two decimals.
constexpr int kOneCDigits = 2;

class DocumentWriter {
 public:
  DocumentWriter(const ImportedCatalogues& catalogues,
                 const DocumentServices& services)
      : catalogues_(&catalogues), services_(&services) {}

  [[nodiscard]] core::Result<std::vector<core::OperationId>> Write(
      const DocumentPlan& plan, const ImportProgress& progress) {
    std::vector<core::OperationId> ids;
    ids.reserve(plan.operations.size());
    for (const PlannedOperation& planned : plan.operations) {
      core::Result<core::Operation> posted =
          Draft(planned, ids).and_then([&](const core::OperationDraft& draft) {
            return services_->operations->Post(draft);
          });
      if (!posted) {
        return core::MakeError(posted.error().code,
                               std::format("importing {}: {}", planned.source,
                                           posted.error().message));
      }
      ids.push_back(posted->id);
      if (progress) {
        progress(planned.document + 1, plan.documents);
      }
    }
    if (progress) {
      progress(plan.documents, plan.documents);
    }
    return ids;
  }

 private:
  [[nodiscard]] core::Result<core::OperationDraft> Draft(
      const PlannedOperation& planned,
      const std::vector<core::OperationId>& ids) {
    const core::Result<core::AccountId> account = Account(planned.account);
    const core::Result<core::Money> amount =
        ToMoney(planned.amount, planned.account.currency);
    if (!account || !amount) {
      return std::unexpected(!account ? account.error() : amount.error());
    }
    core::Result<core::OperationDraft> draft =
        Shape(planned, *account, *amount, ids);
    if (draft) {
      std::vector<core::LabelId> labels;
      labels.reserve(planned.labels.size());
      for (const OneCRef& label : planned.labels) {
        labels.push_back(catalogues_->labels.at(label));
      }
      draft->SetLabels(std::move(labels));
    }
    return draft;
  }

  // The draft of the planned operation's type.
  [[nodiscard]] core::Result<core::OperationDraft> Shape(
      const PlannedOperation& planned, core::AccountId account,
      const core::Money& amount, const std::vector<core::OperationId>& ids) {
    const auto category = [&] {
      return catalogues_->categories.at(planned.category.value());
    };
    switch (planned.type) {
      case core::OperationType::kExpense: {
        std::vector<core::Share> shares;
        if (!planned.share_person.empty()) {
          const core::Result<core::AccountId> debt = Account({
              .wallet = {},
              .person = planned.share_person,
              .currency = planned.account.currency,
          });
          const core::Result<core::Money> share =
              ToMoney(planned.share, planned.account.currency);
          if (!debt || !share) {
            return std::unexpected(!debt ? debt.error() : share.error());
          }
          shares.push_back({.account_id = *debt, .amount = *share});
        }
        return core::OperationDraft::Expense(planned.date, account, category(),
                                             amount, planned.comment,
                                             std::move(shares));
      }
      case core::OperationType::kIncome:
        return core::OperationDraft::Income(planned.date, account, category(),
                                            amount, planned.comment);
      case core::OperationType::kRefund: {
        std::optional<core::OperationId> refund_of;
        if (planned.refund_of.has_value()) {
          refund_of = ids.at(*planned.refund_of);
        }
        return core::OperationDraft::Refund(planned.date, account, category(),
                                            amount, planned.comment, refund_of);
      }
      case core::OperationType::kTransfer: {
        if (!planned.to.has_value()) {
          return core::MakeError(core::ErrorCode::kInvalidArgument,
                                 "a transfer without a receiver");
        }
        const PlannedAccountRef& to = *planned.to;
        const core::Result<core::AccountId> to_account = Account(to);
        const core::Result<core::Money> amount_in =
            ToMoney(planned.amount_in, to.currency);
        if (!to_account || !amount_in) {
          return std::unexpected(!to_account ? to_account.error()
                                             : amount_in.error());
        }
        return core::OperationDraft::Transfer(planned.date, account, amount,
                                              *to_account, *amount_in,
                                              planned.comment);
      }
    }
    return core::MakeError(core::ErrorCode::kInvalidArgument,
                           "an unknown operation type");
  }

  // A wallet's account, or a person's debt account (created when first
  // needed).
  [[nodiscard]] core::Result<core::AccountId> Account(
      const PlannedAccountRef& ref) {
    if (!ref.wallet.empty()) {
      return catalogues_->accounts.at(ref.wallet).id;
    }
    const auto key = std::make_pair(ref.person, ref.currency);
    if (const auto found = debt_accounts_.find(key);
        found != debt_accounts_.end()) {
      return found->second;
    }
    return services_->debts
        ->DebtAccount(catalogues_->people.at(ref.person), ref.currency)
        .transform([&](const core::Account& account) {
          debt_accounts_.emplace(key, account.id);
          return account.id;
        });
  }

  // Hundredths in the currency's minor units: exact, or an error.
  [[nodiscard]] core::Result<core::Money> ToMoney(OneCAmount amount,
                                                  core::CurrencyCode code) {
    auto digits = minor_digits_.find(code);
    if (digits == minor_digits_.end()) {
      const core::Result<core::Currency> currency =
          services_->currencies->Get(code);
      if (!currency) {
        return std::unexpected(currency.error());
      }
      digits = minor_digits_.emplace(code, currency->minor_digits()).first;
    }
    std::int64_t minor = amount.hundredths;
    for (int i = kOneCDigits; i < digits->second; ++i) {
      minor *= 10;
    }
    for (int i = digits->second; i < kOneCDigits; ++i) {
      if (minor % 10 != 0) {
        return core::MakeError(
            core::ErrorCode::kInvalidArgument,
            std::format("the amount {} has more decimals than {} has ({})",
                        core::FormatAmount(amount.hundredths, kOneCDigits),
                        code.code(), digits->second));
      }
      minor /= 10;
    }
    return core::Money(minor, code);
  }

  const ImportedCatalogues* catalogues_;
  const DocumentServices* services_;
  std::map<std::pair<OneCRef, core::CurrencyCode>, core::AccountId>
      debt_accounts_;
  std::map<core::CurrencyCode, int> minor_digits_;
};

}  // namespace

core::Result<std::vector<core::OperationId>> WriteDocuments(
    const DocumentPlan& plan, const ImportedCatalogues& catalogues,
    const DocumentServices& services, const ImportProgress& progress) {
  return DocumentWriter(catalogues, services).Write(plan, progress);
}

}  // namespace mymoney::importer
