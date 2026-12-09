#include "ui/controllers/person_editor.h"

#include <expected>
#include <optional>
#include <utility>

#include <QJSEngine>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QtGlobal>

#include "core/check.h"
#include "core/error.h"
#include "core/person.h"
#include "core/repositories/person_repository.h"
#include "core/services/person_service.h"
#include "core/strong_id.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {

PersonEditor::PersonEditor(core::PersonRepository* persons,
                           core::PersonService* service, QObject* parent)
    : QObject(parent), persons_(persons), service_(service) {
  core::Check(persons_ != nullptr && service_ != nullptr,
              "PersonEditor needs a PersonRepository and a PersonService");
}

PersonEditor* PersonEditor::create(QQmlEngine* qml_engine,
                                   QJSEngine* /*js_engine*/) {
  return SingletonInstance<PersonEditor>::ForEngine(qml_engine);
}

void PersonEditor::setName(const QString& name) {
  if (name != name_) {
    name_ = name;
    emit changed();
  }
}

void PersonEditor::setArchived(bool archived) {
  if (archived != archived_) {
    archived_ = archived;
    emit changed();
  }
}

void PersonEditor::startNew() {
  person_.reset();
  name_.clear();
  archived_ = false;
  error_text_.clear();
  emit changed();
}

bool PersonEditor::load(qint64 person_id) {
  startNew();
  core::Result<core::Person> person = persons_->Get(core::PersonId(person_id));
  if (!person) {
    error_text_ = QString::fromStdString(person.error().message);
    emit changed();
    return false;
  }
  name_ = QString::fromStdString(person->name);
  archived_ = person->archived;
  person_ = std::move(*person);
  emit changed();
  return true;
}

bool PersonEditor::save() {
  const QString name = name_.trimmed();
  const core::Status status =
      person_.has_value()
          ? SaveExisting(*person_, name)
          : service_->Create(name.toStdString()).transform([](auto&&) {});
  if (!status) {
    error_text_ = QString::fromStdString(status.error().message);
    emit changed();
    return false;
  }
  error_text_.clear();
  emit changed();
  emit saved();
  return true;
}

core::Status PersonEditor::SaveExisting(const core::Person& stored,
                                        const QString& name) {
  // Unarchived first, so an archived person can be renamed in one save;
  // archived last, after the rename.
  if (!archived_ && stored.archived) {
    if (core::Status status = service_->Unarchive(stored.id); !status) {
      return status;
    }
  }
  if (name.toStdString() != stored.name) {
    if (core::Result<core::Person> renamed =
            service_->Rename(stored.id, name.toStdString());
        !renamed) {
      return std::unexpected(renamed.error());
    }
  }
  if (archived_ && !stored.archived) {
    return service_->Archive(stored.id);
  }
  return {};
}

}  // namespace mymoney::ui
