#ifndef MYMONEY_CORE_REPOSITORIES_PERSON_REPOSITORY_H_
#define MYMONEY_CORE_REPOSITORIES_PERSON_REPOSITORY_H_

#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/person.h"
#include "core/strong_id.h"

namespace mymoney::core {

// Storage of people (ADR-0023). Validation is the job of PersonService; a
// repository only stores.
class PersonRepository {
 public:
  virtual ~PersonRepository() = default;

  // Stores a new, active person and returns it with its id. Names are unique:
  // a storage error if the name is taken.
  [[nodiscard]] virtual Result<Person> Add(std::string_view name) = 0;
  // kNotFound if there is no person with this id.
  [[nodiscard]] virtual Result<Person> Get(PersonId id) = 0;
  // kNotFound if there is no person with this name.
  [[nodiscard]] virtual Result<Person> GetByName(std::string_view name) = 0;
  // All people, archived too, ordered by id.
  [[nodiscard]] virtual Result<std::vector<Person>> List() = 0;
  // kNotFound if there is no person with this id; a storage error if the
  // name is taken.
  [[nodiscard]] virtual Status Rename(PersonId id, std::string_view name) = 0;
  // Archives or restores the person together with all their debt accounts,
  // in one step. kNotFound if there is no person with this id.
  [[nodiscard]] virtual Status SetArchived(PersonId id, bool archived) = 0;
};

}  // namespace mymoney::core

#endif  // MYMONEY_CORE_REPOSITORIES_PERSON_REPOSITORY_H_
