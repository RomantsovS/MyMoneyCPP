#ifndef MYMONEY_UI_CONTROLLERS_PERSON_EDITOR_H_
#define MYMONEY_UI_CONTROLLERS_PERSON_EDITOR_H_

#include <optional>

#include <QObject>
#include <QString>
#include <QtGlobal>
#include <QtQmlIntegration>

#include "core/error.h"
#include "core/person.h"
#include "core/repositories/person_repository.h"
#include "core/services/person_service.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The state behind the person form (ADR-0023): a new person (a name) or an
// existing one (name, archived). Archiving needs all of the person's debts
// at zero; the core says so on save().
class PersonEditor : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(bool isNew READ isNew NOTIFY changed FINAL)
  Q_PROPERTY(qint64 personId READ personId NOTIFY changed FINAL)
  Q_PROPERTY(QString name READ name WRITE setName NOTIFY changed FINAL)
  Q_PROPERTY(bool archived READ archived WRITE setArchived NOTIFY changed FINAL)
  // A name is filled in; the core checks the rest on save().
  Q_PROPERTY(bool valid READ valid NOTIFY changed FINAL)
  // Empty unless the last load() or save() failed.
  Q_PROPERTY(QString errorText READ errorText NOTIFY changed FINAL)

 public:
  // The repository and the service are not owned and must outlive the editor.
  PersonEditor(core::PersonRepository* persons, core::PersonService* service,
               QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static PersonEditor* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  [[nodiscard]] bool isNew() const { return !person_.has_value(); }
  [[nodiscard]] qint64 personId() const {
    return person_.has_value() ? person_->id.value() : -1;
  }
  [[nodiscard]] QString name() const { return name_; }
  void setName(const QString& name);
  [[nodiscard]] bool archived() const { return archived_; }
  void setArchived(bool archived);
  [[nodiscard]] bool valid() const { return !name_.trimmed().isEmpty(); }
  [[nodiscard]] QString errorText() const { return error_text_; }

  // An empty form for a new person.
  Q_INVOKABLE void startNew();
  // The form for an existing person; false (and errorText) if it fails.
  Q_INVOKABLE bool load(qint64 person_id);
  // Creates or updates the person; the name is trimmed first. True and
  // saved() on success; false and errorText otherwise.
  Q_INVOKABLE bool save();

 signals:
  void changed();
  void saved();

 private:
  [[nodiscard]] core::Status SaveExisting(const core::Person& stored,
                                          const QString& name);

  core::PersonRepository* persons_;
  core::PersonService* service_;

  std::optional<core::Person> person_;  // as stored; nullopt for a new one
  QString name_;
  bool archived_ = false;
  QString error_text_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_CONTROLLERS_PERSON_EDITOR_H_
