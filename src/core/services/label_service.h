#ifndef MYMONEY_CORE_SERVICES_LABEL_SERVICE_H_
#define MYMONEY_CORE_SERVICES_LABEL_SERVICE_H_

#include <string_view>

#include "core/error.h"
#include "core/label.h"
#include "core/repositories/label_repository.h"
#include "core/strong_id.h"

namespace mymoney::core {

// Creates, renames, archives and deletes labels, enforcing the rules
// (ADR-0024). Names are trimmed: "Rome " and "Rome" are the same label.
class LabelService {
 public:
  // The repository is not owned and must outlive the service.
  explicit LabelService(LabelRepository* labels);

  // The name must not be blank and not used by another label.
  [[nodiscard]] Result<Label> Create(std::string_view name);
  // A new name follows the rules of Create(); keeping the old name is fine.
  [[nodiscard]] Result<Label> Rename(LabelId id, std::string_view name);
  // An archived label stays on its operations but is not added to others.
  [[nodiscard]] Status Archive(LabelId id);
  [[nodiscard]] Status Unarchive(LabelId id);
  // kRuleViolation if an operation has the label: archive it instead.
  [[nodiscard]] Status Delete(LabelId id);

 private:
  LabelRepository* labels_;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_SERVICES_LABEL_SERVICE_H_
