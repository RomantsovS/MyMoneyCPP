#include "ui/controllers/label_editor.h"

#include <cstdint>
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
#include "core/label.h"
#include "core/repositories/label_repository.h"
#include "core/services/label_service.h"
#include "core/strong_id.h"
#include "ui/models/labels_model.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {

LabelEditor::LabelEditor(core::LabelRepository* labels,
                         core::LabelService* service, QObject* parent)
    : QObject(parent), labels_(labels), service_(service) {
  core::Check(labels_ != nullptr && service_ != nullptr,
              "LabelEditor needs a LabelRepository and a LabelService");
}

LabelEditor* LabelEditor::create(QQmlEngine* qml_engine,
                                 QJSEngine* /*js_engine*/) {
  return SingletonInstance<LabelEditor>::ForEngine(qml_engine);
}

void LabelEditor::setName(const QString& name) {
  if (name != name_) {
    name_ = name;
    emit changed();
  }
}

void LabelEditor::setArchived(bool archived) {
  if (archived != archived_) {
    archived_ = archived;
    emit changed();
  }
}

QString LabelEditor::countText() const {
  return label_.has_value() ? OperationCountText(operation_count_) : QString();
}

void LabelEditor::startNew() {
  label_.reset();
  operation_count_ = 0;
  name_.clear();
  archived_ = false;
  error_text_.clear();
  emit changed();
}

bool LabelEditor::load(qint64 label_id) {
  startNew();
  const core::LabelId id(label_id);
  core::Result<core::Label> label = labels_->Get(id);
  const core::Result<std::int64_t> count =
      label.and_then([&](const core::Label& /*found*/) {
        return labels_->CountOperations(id);
      });
  if (!count) {
    error_text_ = QString::fromStdString(count.error().message);
    emit changed();
    return false;
  }
  name_ = QString::fromStdString(label->name);
  archived_ = label->archived;
  operation_count_ = *count;
  label_ = std::move(*label);
  emit changed();
  return true;
}

bool LabelEditor::save() {
  const QString name = name_.trimmed();
  const core::Status status =
      label_.has_value()
          ? SaveExisting(*label_, name)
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

bool LabelEditor::deleteLabel() {
  if (!label_.has_value()) {
    return false;
  }
  if (const core::Status status = service_->Delete(label_->id); !status) {
    error_text_ = QString::fromStdString(status.error().message);
    emit changed();
    return false;
  }
  error_text_.clear();
  emit changed();
  emit saved();
  return true;
}

core::Status LabelEditor::SaveExisting(const core::Label& stored,
                                       const QString& name) {
  // As for a person: unarchived first, archived last, so an archived label
  // can be renamed in one save.
  if (!archived_ && stored.archived) {
    if (core::Status status = service_->Unarchive(stored.id); !status) {
      return status;
    }
  }
  if (name.toStdString() != stored.name) {
    if (core::Result<core::Label> renamed =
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
