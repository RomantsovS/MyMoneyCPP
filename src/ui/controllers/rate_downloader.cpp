#include "ui/controllers/rate_downloader.h"

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QJSEngine>
#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QUtf8StringView>

#include "core/check.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/rate_feed.h"
#include "core/services/rate_update_service.h"
#include "ui/rate_text.h"
#include "ui/singleton_instance.h"

namespace mymoney::ui {
namespace {

QString Codes(const std::vector<core::CurrencyCode>& codes) {
  QStringList list;
  for (const core::CurrencyCode code : codes) {
    list.append(QUtf8StringView(code.code()).toString());
  }
  return list.join(QStringLiteral(", "));
}

QString ReportText(const core::RateUpdateReport& report) {
  QStringList lines;
  const auto stored = static_cast<int>(report.stored.size());
  if (stored == 0) {
    lines.append(RateDownloader::tr("No new rates."));
  } else if (stored == 1) {
    lines.append(RateDownloader::tr("1 new rate."));
  } else {
    lines.append(RateDownloader::tr("%1 new rates.").arg(stored));
  }
  if (!report.added_currencies.empty()) {
    lines.append(
        RateDownloader::tr("Added currencies the rates are quoted in: %1.")
            .arg(Codes(report.added_currencies)));
  }
  if (!report.without_feed.empty()) {
    lines.append(
        RateDownloader::tr("No feed has rates for %1: enter them by hand.")
            .arg(Codes(report.without_feed)));
  }
  for (const std::string& problem : report.problems) {
    lines.append(QString::fromStdString(problem) + u'.');
  }
  return lines.join(u'\n');
}

// "ECB: updated 7 Dec 2026", or the last error; empty for a feed never used.
QString FeedLine(core::RateFeed feed, const core::RateFeedStatus& status) {
  const QString name = QUtf8StringView(core::RateFeedName(feed)).toString();
  if (!status.last_error.empty()) {
    QString line = RateDownloader::tr("%1: the last download failed: %2")
                       .arg(name, QString::fromStdString(status.last_error));
    if (status.last_success.has_value()) {
      line += RateDownloader::tr(" (last update %1)")
                  .arg(FormatRateDate(*status.last_success));
    }
    return line;
  }
  if (status.last_success.has_value()) {
    return RateDownloader::tr("%1: updated %2")
        .arg(name, FormatRateDate(*status.last_success));
  }
  return {};
}

}  // namespace

RateDownloader::RateDownloader(core::RateUpdateService* service, Fetch fetch,
                               Today today, QObject* parent)
    : QObject(parent),
      service_(service),
      fetch_(std::move(fetch)),
      today_(std::move(today)) {
  core::Check(service_ != nullptr && fetch_ && today_,
              "RateDownloader needs its service, a transport and a clock");
}

RateDownloader* RateDownloader::create(QQmlEngine* qml_engine,
                                       QJSEngine* /*js_engine*/) {
  return SingletonInstance<RateDownloader>::ForEngine(qml_engine);
}

void RateDownloader::update() {
  if (busy_) {
    return;
  }
  busy_ = true;
  fetched_.clear();
  emit changed();
  FetchNext();
}

void RateDownloader::updateIfDue() {
  const std::chrono::year_month_day today = today_();
  for (const core::RateFeed feed : core::kAllRateFeeds) {
    const core::Result<core::RateFeedStatus> status =
        service_->FeedStatus(feed);
    if (status && status->last_success == today) {
      refreshStatus();
      return;
    }
  }
  update();
}

void RateDownloader::refreshStatus() {
  QStringList lines;
  for (const core::RateFeed feed : core::kAllRateFeeds) {
    const core::Result<core::RateFeedStatus> status =
        service_->FeedStatus(feed);
    if (!status) {
      lines = {QString::fromStdString(status.error().message)};
      break;
    }
    if (QString line = FeedLine(feed, *status); !line.isEmpty()) {
      lines.append(std::move(line));
    }
  }
  status_text_ = lines.isEmpty() ? tr("Rates have not been downloaded yet.")
                                 : lines.join(u'\n');
  emit changed();
}

void RateDownloader::FetchNext() {
  const core::Result<std::optional<core::RateFeed>> next =
      service_->NextFeed(fetched_);
  if (!next) {
    Finish(QString::fromStdString(next.error().message));
    return;
  }
  if (!next->has_value()) {
    StoreFetched();
    return;
  }
  const core::RateFeed feed = **next;
  const QUrl url(QUtf8StringView(core::RateFeedUrl(feed)).toString());
  // A download can outlive the downloader when the app closes.
  fetch_(url, [self = QPointer(this), feed](core::Result<std::string> body) {
    if (self.isNull()) {
      return;
    }
    self->fetched_.push_back({.feed = feed, .body = std::move(body)});
    self->FetchNext();
  });
}

void RateDownloader::StoreFetched() {
  const core::Result<core::RateUpdateReport> report =
      service_->Store(fetched_, today_());
  fetched_.clear();
  if (!report) {
    Finish(QString::fromStdString(report.error().message));
    return;
  }
  Finish(ReportText(*report));
  emit updated();
}

void RateDownloader::Finish(const QString& result) {
  busy_ = false;
  result_text_ = result;
  refreshStatus();  // emits changed()
}

}  // namespace mymoney::ui
