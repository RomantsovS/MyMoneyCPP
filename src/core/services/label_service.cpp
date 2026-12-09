#include "core/services/label_service.h"

#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <string_view>
#include <utility>

#include "core/check.h"
#include "core/error.h"
#include "core/label.h"
#include "core/repositories/label_repository.h"
#include "core/strong_id.h"
#include "core/validation.h"

namespace mymoney::core {

LabelService::LabelService(LabelRepository* labels) : labels_(labels) {
  Check(labels_ != nullptr, "LabelService needs a LabelRepository");
}

Result<Label> LabelService::Create(std::string_view name) {
  name = TrimName(name);
  return ValidateName(name, "label")
      .and_then([&] {
        return CheckNameIsFree(labels_->GetByName(name), "label", name);
      })
      .and_then([&] { return labels_->Add(name); });
}

Result<Label> LabelService::Rename(LabelId id, std::string_view name) {
  name = TrimName(name);
  Result<Label> label = labels_->Get(id);
  if (!label || label->name == name) {
    return label;  // unknown id, or nothing to change
  }
  return ValidateName(name, "label")
      .and_then([&] {
        return CheckNameIsFree(labels_->GetByName(name), "label", name);
      })
      .and_then([&] { return labels_->Rename(id, name); })
      .transform([&] {
        label->name = std::string(name);
        return std::move(*label);
      });
}

Status LabelService::Archive(LabelId id) {
  return labels_->SetArchived(id, true);
}

Status LabelService::Unarchive(LabelId id) {
  return labels_->SetArchived(id, false);
}

Status LabelService::Delete(LabelId id) {
  const Result<Label> label = labels_->Get(id);
  if (!label) {
    return std::unexpected(label.error());
  }
  const Result<std::int64_t> used = labels_->CountOperations(id);
  if (!used) {
    return std::unexpected(used.error());
  }
  if (*used > 0) {
    return MakeError(
        ErrorCode::kRuleViolation,
        std::format("label '{}' is used by {} operation{}; archive it instead",
                    label->name, *used, *used == 1 ? "" : "s"));
  }
  return labels_->Delete(id);
}

}  // namespace mymoney::core
