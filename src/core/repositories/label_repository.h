#ifndef MYMONEY_CORE_REPOSITORIES_LABEL_REPOSITORY_H_
#define MYMONEY_CORE_REPOSITORIES_LABEL_REPOSITORY_H_

#include <cstdint>
#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/label.h"
#include "core/strong_id.h"

namespace mymoney::core {

// Storage of the label catalogue (ADR-0024). Which operations have a label
// is stored with the operations (OperationDraft::labels()). Validation is the
// job of LabelService; a repository only stores.
class LabelRepository {
 public:
  virtual ~LabelRepository() = default;

  // Stores a new, active label and returns it with its id. Names are unique:
  // a storage error if the name is taken.
  [[nodiscard]] virtual Result<Label> Add(std::string_view name) = 0;
  // kNotFound if there is no label with this id.
  [[nodiscard]] virtual Result<Label> Get(LabelId id) = 0;
  // kNotFound if there is no label with this name.
  [[nodiscard]] virtual Result<Label> GetByName(std::string_view name) = 0;
  // All labels, archived too, ordered by name.
  [[nodiscard]] virtual Result<std::vector<Label>> List() = 0;
  // kNotFound if there is no label with this id; a storage error if the name
  // is taken.
  [[nodiscard]] virtual Status Rename(LabelId id, std::string_view name) = 0;
  // kNotFound if there is no label with this id.
  [[nodiscard]] virtual Status SetArchived(LabelId id, bool archived) = 0;
  // kNotFound if there is no label with this id; a storage error if an
  // operation has it.
  [[nodiscard]] virtual Status Delete(LabelId id) = 0;
  // How many operations have this label; 0 for an unknown id.
  [[nodiscard]] virtual Result<std::int64_t> CountOperations(LabelId id) = 0;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_REPOSITORIES_LABEL_REPOSITORY_H_
