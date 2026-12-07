#ifndef MYMONEY_UI_NETWORK_FETCH_H_
#define MYMONEY_UI_NETWORK_FETCH_H_

#include "ui/controllers/rate_downloader.h"

class QNetworkAccessManager;

namespace mymoney::ui {

// The app's transport for RateDownloader (ADR-0020): an HTTP GET with Qt
// Network that hands the response body back as bytes. It knows nothing about
// rates. `manager` is not owned and must outlive every download.
[[nodiscard]] RateDownloader::Fetch NetworkFetch(
    QNetworkAccessManager* manager);

}  // namespace mymoney::ui

#endif  // MYMONEY_UI_NETWORK_FETCH_H_
