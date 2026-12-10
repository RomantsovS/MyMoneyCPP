#include "ui/models/labels_model.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <utility>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QJSEngine>
#include <QModelIndex>
#include <QObject>
#include <QQmlEngine>
#include <QString>
#include <QVariant>
#include <QtGlobal>

#include "core/check.h"
#include "core/error.h"
#include "core/label.h"
#include "core/repositories/label_repository.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {

QString OperationCountText(std::int64_t count) {
  if (count == 0) {
    return LabelsModel::tr("No operations");
  }
  return count == 1 ? LabelsModel::tr("1 operation")
                    : LabelsModel::tr("%1 operations").arg(count);
}

LabelsModel::LabelsModel(core::LabelRepository* labels, QObject* parent)
    : QAbstractListModel(parent), labels_(labels) {
  core::Check(labels_ != nullptr, "LabelsModel needs a LabelRepository");
}

LabelsModel* LabelsModel::create(QQmlEngine* qml_engine,
                                 QJSEngine* /*js_engine*/) {
  return SingletonInstance<LabelsModel>::ForEngine(qml_engine);
}

int LabelsModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant LabelsModel::data(const QModelIndex& index, int role) const {
  if (!checkIndex(index, CheckIndexOption::IndexIsValid |
                             CheckIndexOption::ParentIsInvalid)) {
    return {};
  }
  const Row& row = rows_.at(static_cast<std::size_t>(index.row()));
  switch (role) {
    case kLabelIdRole:
      return QVariant::fromValue(static_cast<qint64>(row.id.value()));
    case Qt::DisplayRole:
    case kNameRole:
      return row.name;
    case kCountTextRole:
      return OperationCountText(row.count);
    case kArchivedRole:
      return row.archived;
    default:
      return {};
  }
}

QHash<int, QByteArray> LabelsModel::roleNames() const {
  return {
      {kLabelIdRole, "labelId"},
      {kNameRole, "name"},
      {kCountTextRole, "countText"},
      {kArchivedRole, "archived"},
  };
}

void LabelsModel::setShowArchived(bool show) {
  if (show != show_archived_) {
    show_archived_ = show;
    reload();
  }
}

void LabelsModel::reload() {
  std::vector<Row> rows;
  const core::Status status = labels_->List().and_then(
      [&](const std::vector<core::Label>& labels) -> core::Status {
        for (const core::Label& label : labels) {
          if (label.archived && !show_archived_) {
            continue;
          }
          const core::Result<std::int64_t> count =
              labels_->CountOperations(label.id);
          if (!count) {
            return std::unexpected(count.error());
          }
          rows.push_back({
              .id = label.id,
              .name = QString::fromStdString(label.name),
              .count = *count,
              .archived = label.archived,
          });
        }
        return {};
      });

  beginResetModel();
  if (status) {
    rows_ = std::move(rows);
    error_text_.clear();
  } else {
    rows_.clear();
    error_text_ = QString::fromStdString(status.error().message);
  }
  endResetModel();
  emit loaded();
}

}  // namespace mymoney::ui
