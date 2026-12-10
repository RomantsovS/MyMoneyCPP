#ifndef MYMONEY_UI_MODELS_LABELS_MODEL_H_
#define MYMONEY_UI_MODELS_LABELS_MODEL_H_

#include <cstdint>
#include <vector>

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QtGlobal>
#include <QtQmlIntegration>

#include "core/repositories/label_repository.h"
#include "core/strong_id.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// The Labels page (ADR-0024): every label by name with the number of
// operations that have it. Archived labels are hidden unless showArchived
// is on.
class LabelsModel : public QAbstractListModel {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(bool showArchived READ showArchived WRITE setShowArchived NOTIFY
                 loaded FINAL)
  Q_PROPERTY(QString errorText READ errorText NOTIFY loaded FINAL)

 public:
  // The roles QML reads, by name (see roleNames()). Qt passes roles as int.
  static constexpr int kLabelIdRole = Qt::UserRole + 1;
  static constexpr int kNameRole = Qt::UserRole + 2;
  // "No operations", "1 operation", "3 operations".
  static constexpr int kCountTextRole = Qt::UserRole + 3;
  static constexpr int kArchivedRole = Qt::UserRole + 4;

  // The repository is not owned and must outlive the model. Call reload()
  // to fill it.
  explicit LabelsModel(core::LabelRepository* labels,
                       QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static LabelsModel* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  // Without a default argument (Google style); call rowCount({}).
  [[nodiscard]] int rowCount(const QModelIndex& parent) const override;
  [[nodiscard]] QVariant data(const QModelIndex& index,
                              int role) const override;
  [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

  [[nodiscard]] bool showArchived() const { return show_archived_; }
  void setShowArchived(bool show);
  // Empty unless the last reload() failed.
  [[nodiscard]] QString errorText() const { return error_text_; }

  // Reads the labels and their counts again.
  Q_INVOKABLE void reload();

 signals:
  void loaded();

 private:
  struct Row {
    core::LabelId id;
    QString name;
    std::int64_t count;
    bool archived;
  };

  core::LabelRepository* labels_;

  bool show_archived_ = false;
  std::vector<Row> rows_;
  QString error_text_;
};

// "No operations", "1 operation", "3 operations".
[[nodiscard]] QString OperationCountText(std::int64_t count);

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_MODELS_LABELS_MODEL_H_
