#ifndef MYMONEY_UI_CONTROLLERS_RATE_DOWNLOADER_H_
#define MYMONEY_UI_CONTROLLERS_RATE_DOWNLOADER_H_

#include <chrono>
#include <functional>
#include <string>
#include <vector>

#include <QObject>
#include <QString>
#include <QUrl>
#include <QtQmlIntegration>

#include "core/error.h"
#include "core/services/rate_update_service.h"

class QJSEngine;
class QQmlEngine;

namespace mymoney::ui {

// Downloads exchange rates (ADR-0020). RateUpdateService names each feed to
// fetch and stores what was fetched; `fetch` only moves the bytes (Qt Network
// in the app, see NetworkFetch; a fake in the tests). Every rule is in the
// service.
class RateDownloader : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_SINGLETON
  Q_PROPERTY(bool busy READ busy NOTIFY changed FINAL)
  // What the last update did ("2 new rates."), or why it failed. Empty
  // before the first update.
  Q_PROPERTY(QString resultText READ resultText NOTIFY changed FINAL)
  // Per feed: the last successful download and the last error.
  Q_PROPERTY(QString statusText READ statusText NOTIFY changed FINAL)

 public:
  // The body of the response, or why there is none.
  using FetchDone = std::function<void(core::Result<std::string>)>;
  // Starts downloading `url`; calls `done` once, later or right away.
  using Fetch = std::function<void(const QUrl& url, FetchDone done)>;
  using Today = std::function<std::chrono::year_month_day()>;

  // The service is not owned and must outlive the downloader.
  RateDownloader(core::RateUpdateService* service, Fetch fetch, Today today,
                 QObject* parent = nullptr);

  // For the QML engine (see SingletonInstance).
  static RateDownloader* create(QQmlEngine* qml_engine, QJSEngine* js_engine);

  [[nodiscard]] bool busy() const { return busy_; }
  [[nodiscard]] QString resultText() const { return result_text_; }
  [[nodiscard]] QString statusText() const { return status_text_; }

  // Downloads what the service asks for and stores the rates; updated()
  // follows. Does nothing while an update is running.
  Q_INVOKABLE void update();
  // On app start: update() unless a download already worked today and no
  // feed failed since.
  Q_INVOKABLE void updateIfDue();
  // Reads the feeds' status again (statusText).
  Q_INVOKABLE void refreshStatus();

 signals:
  void changed();
  // After an update stored its rates: the lists show the new rates.
  void updated();

 private:
  // Asks the service for the next feed and fetches it, or stores everything
  // fetched when nothing more is needed.
  void FetchNext();
  void StoreFetched();
  // Ends the update with `result` as resultText.
  void Finish(const QString& result);

  core::RateUpdateService* service_;
  Fetch fetch_;
  Today today_;

  std::vector<core::FetchedFeed> fetched_;
  bool busy_ = false;
  QString result_text_;
  QString status_text_;
};

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_CONTROLLERS_RATE_DOWNLOADER_H_
