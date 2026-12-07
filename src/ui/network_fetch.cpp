#include "ui/network_fetch.h"

#include <chrono>
#include <cstddef>
#include <string>
#include <utility>

#include <QByteArray>
#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QString>
#include <QUrl>

#include "core/check.h"
#include "core/error.h"
#include "ui/controllers/rate_downloader.h"

namespace mymoney::ui {
namespace {

// A feed is a few kilobytes: a download that stalls this long has failed.
constexpr std::chrono::seconds kTransferTimeout{30};

}  // namespace

RateDownloader::Fetch NetworkFetch(QNetworkAccessManager* manager) {
  core::Check(manager != nullptr, "NetworkFetch needs a network manager");
  return [manager](const QUrl& url, RateDownloader::FetchDone done) {
    QNetworkRequest request(url);
    request.setTransferTimeout(kTransferTimeout);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("MyMoney/%1")
                          .arg(QCoreApplication::applicationVersion()));
    QNetworkReply* reply = manager->get(request);
    // The reply is the context: if it is destroyed first, nothing runs.
    QObject::connect(
        reply, &QNetworkReply::finished, reply,
        [reply, url, done = std::move(done)] {
          reply->deleteLater();
          if (reply->error() != QNetworkReply::NoError) {
            done(core::MakeError(core::ErrorCode::kNotFound,
                                 QStringLiteral("cannot download %1: %2")
                                     .arg(url.toString(), reply->errorString())
                                     .toStdString()));
            return;
          }
          const QByteArray body = reply->readAll();
          done(std::string(body.constData(),
                           static_cast<std::size_t>(body.size())));
        });
  };
}

}  // namespace mymoney::ui
