#ifndef MYMONEY_UI_CONTROLLERS_LABEL_EDITOR_H_
#define MYMONEY_UI_CONTROLLERS_LABEL_EDITOR_H_

#include <cstdint>
#include <optional>

#include <QObject>
#include <QString>
#include <QtGlobal>
#include <QtQmlIntegration>

#include "core/error.h"
#include "core/label.h"
#include "core/repositories/label_repository.h"
#include "core/services/label_service.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The state behind the label form (ADR-0024): a new label (a name) or an
// existing one (name, archived), which can be deleted while no operation
// has it.
class LabelEditor : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(bool isNew READ isNew NOTIFY changed FINAL)
  Q_PROPERTY(qint64 labelId READ labelId NOTIFY changed FINAL)
  Q_PROPERTY(QString name READ name WRITE setName NOTIFY changed FINAL)
  Q_PROPERTY(bool archived READ archived WRITE setArchived NOTIFY changed FINAL)
  // An existing label: "3 operations" (as stored); empty for a new one.
  Q_PROPERTY(QString countText READ countText NOTIFY changed FINAL)
  // An existing label that no operation has: deleteLabel() works.
  Q_PROPERTY(bool canDelete READ canDelete NOTIFY changed FINAL)
  // A name is filled in; the core checks the rest on save().
  Q_PROPERTY(bool valid READ valid NOTIFY changed FINAL)
  // Empty unless the last load(), save() or deleteLabel() failed.
  Q_PROPERTY(QString errorText READ errorText NOTIFY changed FINAL)

 public:
  // The repository and the service are not owned and must outlive the editor.
  LabelEditor(core::LabelRepository* labels, core::LabelService* service,
              QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static LabelEditor* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  [[nodiscard]] bool isNew() const { return !label_.has_value(); }
  [[nodiscard]] qint64 labelId() const {
    return label_.has_value() ? label_->id.value() : -1;
  }
  [[nodiscard]] QString name() const { return name_; }
  void setName(const QString& name);
  [[nodiscard]] bool archived() const { return archived_; }
  void setArchived(bool archived);
  [[nodiscard]] QString countText() const;
  [[nodiscard]] bool canDelete() const {
    return label_.has_value() && operation_count_ == 0;
  }
  [[nodiscard]] bool valid() const { return !name_.trimmed().isEmpty(); }
  [[nodiscard]] QString errorText() const { return error_text_; }

  // An empty form for a new label.
  Q_INVOKABLE void startNew();
  // The form for an existing label; false (and errorText) if it fails.
  Q_INVOKABLE bool load(qint64 label_id);
  // Creates or updates the label; the name is trimmed first. True and
  // saved() on success; false and errorText otherwise.
  Q_INVOKABLE bool save();
  // Deletes the label being edited; the core refuses while an operation has
  // it. True and saved() on success; false and errorText otherwise.
  Q_INVOKABLE bool deleteLabel();

 signals:
  void changed();
  void saved();

 private:
  [[nodiscard]] core::Status SaveExisting(const core::Label& stored,
                                          const QString& name);

  core::LabelRepository* labels_;
  core::LabelService* service_;

  std::optional<core::Label> label_;  // as stored; nullopt for a new one
  std::int64_t operation_count_ = 0;  // of the stored label
  QString name_;
  bool archived_ = false;
  QString error_text_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_CONTROLLERS_LABEL_EDITOR_H_
