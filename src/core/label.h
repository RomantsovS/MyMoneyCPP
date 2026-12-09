#ifndef MYMONEY_CORE_LABEL_H_
#define MYMONEY_CORE_LABEL_H_

#include <string>

#include "core/strong_id.h"

namespace mymoney::core {

// A tag that marks operations of one occasion, e.g. "Vacation 2026.08"
// (ADR-0024). An operation has any number of labels.
struct Label {
  LabelId id;
  std::string name;  // unique, like account names
  // An archived label is not added to operations any more; the operations
  // that have it keep it.
  bool archived = false;

  friend bool operator==(const Label&, const Label&) = default;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_LABEL_H_
