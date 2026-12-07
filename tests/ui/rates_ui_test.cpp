// The exchange-rate parts of the UI (ADR-0020): the converted total on the
// Accounts page, the Currencies page model, the downloader and a currency's
// page. No test touches the network: the downloader gets a fake transport.

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariant>
#include <QVariantMap>

#include <gtest/gtest.h>

#include "core/account.h"
#include "core/currency.h"
#include "core/currency_code.h"
#include "core/error.h"
#include "core/exchange_rate.h"
#include "core/rate_feed.h"
#include "core/rate_feed_samples.h"
#include "core/test_util.h"
#include "ui/controllers/rate_downloader.h"
#include "ui/controllers/rate_editor.h"
#include "ui/models/account_list_model.h"
#include "ui/models/currency_rates_model.h"
#include "ui/qt_print.h"
#include "ui/ui_test_base.h"

namespace mymoney::ui::test {
namespace {

// u"..."_s is a QString, "..."_L1 a Latin-1 string.
using Qt::Literals::StringLiterals::operator""_L1;
using Qt::Literals::StringLiterals::operator""_s;

using core::test::Date;
using core::test::kEur;
using core::test::kUsd;

constexpr core::CurrencyCode kKzt("KZT");
constexpr core::CurrencyCode kUsdt("USDT");

std::chrono::year_month_day Today() { return Date(2026, 12, 7); }

class RatesUiTest : public UiTest {
 protected:
  // The ECB's "1 EUR = 1.0801 USD" of 2026-12-04.
  void AddUsdRate() {
    ASSERT_TRUE(services_.rates()->Put(
        core::ExchangeRate::Create({
                                       .currency = kUsd,
                                       .quote = kEur,
                                       .date = Date(2026, 12, 4),
                                       .base = core::RateBase::kQuote,
                                       .units = 1,
                                       .value = 108'010'000,
                                       .origin = core::RateOrigin::kEcb,
                                   })
            .value()));
  }

  AccountListModel accounts_{
      services_.accounts(),        services_.currencies(),
      services_.balance_service(), services_.conversion_service(),
      services_.settings(),        Today};
};

// --- The converted total on the Accounts page -------------------------------

TEST_F(RatesUiTest, AccountsShowTheTotalInTheDisplayCurrency) {
  AddCurrency(kEur);
  AddCurrency(kUsd);
  AddUsdRate();
  AddIncome(AddAccount("Card", kEur), 100000);
  AddIncome(AddAccount("Cash", kUsd), 10801);

  accounts_.reload();

  // Without a setting: EUR, as an account uses it. 108.01 USD = 100.00 EUR.
  EXPECT_EQ(accounts_.displayCurrency(), u"EUR"_s);
  EXPECT_EQ(accounts_.convertedTotal(), u"1,100.00 EUR"_s);
  EXPECT_TRUE(accounts_.convertedNote().isEmpty());

  // 1000.00 EUR = 1080.10 USD.
  const QSignalSpy loaded(&accounts_, &AccountListModel::loaded);
  accounts_.setDisplayCurrency(u"USD"_s);
  EXPECT_EQ(loaded.count(), 1);
  EXPECT_EQ(accounts_.convertedTotal(), u"1,188.11 USD"_s);

  // The choice is stored in the database.
  AccountListModel other{
      services_.accounts(),        services_.currencies(),
      services_.balance_service(), services_.conversion_service(),
      services_.settings(),        Today};
  other.reload();
  EXPECT_EQ(other.displayCurrency(), u"USD"_s);
}

TEST_F(RatesUiTest, ACurrencyWithoutARateIsNamedNotCountedAsZero) {
  AddCurrency(kEur);
  AddCurrency(kUsd);
  AddCurrency(kKzt);
  AddUsdRate();
  AddIncome(AddAccount("Card", kEur), 100000);
  AddIncome(AddAccount("Cash", kUsd), 10801);
  AddIncome(AddAccount("Kaspi", kKzt), 5000000);

  accounts_.reload();

  EXPECT_EQ(accounts_.convertedTotal(), u"1,100.00 EUR"_s);
  EXPECT_EQ(accounts_.convertedNote(), u"without KZT (no rate)"_s);
}

TEST_F(RatesUiTest, NoConvertedTotalWhenAllIsInTheDisplayCurrency) {
  AddCurrency(kEur);
  AddCurrency(kUsd);
  AddIncome(AddAccount("Card", kEur), 100000);
  AddAccount("Cash", kEur);

  accounts_.reload();

  EXPECT_EQ(accounts_.totals(), QStringList{"1,000.00 EUR"_L1});
  EXPECT_TRUE(accounts_.convertedTotal().isEmpty());

  // One currency, but not the display currency: converted.
  accounts_.setDisplayCurrency(u"USD"_s);
  AddUsdRate();
  accounts_.reload();
  EXPECT_EQ(accounts_.convertedTotal(), u"1,080.10 USD"_s);
}

TEST_F(RatesUiTest, WithoutEurTheFirstCurrencyIsTheDefault) {
  AddCurrency(kUsd);
  AddCurrency(kKzt);
  AddAccount("Dollars", kUsd);
  AddAccount("Kaspi", kKzt);

  accounts_.reload();

  EXPECT_EQ(accounts_.displayCurrency(), u"KZT"_s);
  // No rates at all: nothing converts, and both are named.
  EXPECT_EQ(accounts_.convertedTotal(), u"0.00 KZT"_s);
  EXPECT_EQ(accounts_.convertedNote(), u"without USD (no rate)"_s);
}

TEST_F(RatesUiTest, AnUnknownDisplayCurrencyIsRefused) {
  AddCurrency(kEur);
  AddCurrency(kUsd);
  AddAccount("Card", kEur);
  AddAccount("Cash", kUsd);
  accounts_.reload();

  accounts_.setDisplayCurrency(u"GBP"_s);

  EXPECT_EQ(accounts_.displayCurrency(), u"EUR"_s);
  EXPECT_FALSE(accounts_.convertedNote().isEmpty());
  EXPECT_FALSE(services_.settings()
                   ->Get(AccountListModel::kDisplayCurrencyKey)
                   .value()
                   .has_value());
}

// --- The Currencies page ----------------------------------------------------

TEST_F(RatesUiTest, CurrenciesShowTheirLatestRateAndSource) {
  AddCurrency(kEur);
  AddCurrency(kUsd);
  AddCurrency(kUsdt);
  ASSERT_TRUE(
      services_.rate_service()->SetRateSource(kUsdt, core::RateSource::kOff));
  AddUsdRate();
  ASSERT_TRUE(services_.rate_service()->SetManualRate({
      .currency = kUsdt,
      .quote = kUsd,
      .date = Date(2026, 12, 1),
      .units = 1,
      .value = 99'950'000,
  }));
  // 8 days after the USD rate: it is old. USDT's is older, but Off.
  CurrencyRatesModel model(services_.currencies(), services_.rates(),
                           [] { return Date(2026, 12, 12); });
  const QAbstractItemModelTester tester(
      &model, QAbstractItemModelTester::FailureReportingMode::Fatal);

  model.reload();

  ASSERT_EQ(model.rowCount({}), 3);
  const auto data = [&](int row, int role) {
    return model.data(model.index(row), role);
  };
  EXPECT_EQ(data(0, CurrencyRatesModel::kCodeRole).toString(), u"EUR"_s);
  EXPECT_TRUE(data(0, CurrencyRatesModel::kRootRole).toBool());
  EXPECT_TRUE(data(0, CurrencyRatesModel::kRateTextRole).toString().isEmpty());

  EXPECT_FALSE(data(1, CurrencyRatesModel::kRootRole).toBool());
  EXPECT_EQ(data(1, CurrencyRatesModel::kRateTextRole).toString(),
            u"1 EUR = 1.0801 USD"_s);
  EXPECT_EQ(data(1, CurrencyRatesModel::kRateInfoRole).toString(),
            u"ECB, 4 Dec 2026"_s);
  EXPECT_TRUE(data(1, CurrencyRatesModel::kOldRole).toBool());
  EXPECT_EQ(data(1, CurrencyRatesModel::kSourceRole).toString(), u"Auto"_s);

  EXPECT_EQ(data(2, CurrencyRatesModel::kRateTextRole).toString(),
            u"1 USDT = 0.9995 USD"_s);
  EXPECT_EQ(data(2, CurrencyRatesModel::kRateInfoRole).toString(),
            u"manual, 1 Dec 2026"_s);
  EXPECT_FALSE(data(2, CurrencyRatesModel::kOldRole).toBool());
  EXPECT_EQ(data(2, CurrencyRatesModel::kSourceRole).toString(), u"Off"_s);
}

// --- Downloading ------------------------------------------------------------

// A transport that answers from the saved feeds, right away or on demand.
class FakeTransport {
 public:
  RateDownloader::Fetch Fetch() {
    return [this](const QUrl& url, RateDownloader::FetchDone done) {
      requested.append(url.toString());
      if (answer_later) {
        pending.push_back(std::move(done));
        return;
      }
      done(Body(url));
    };
  }

  [[nodiscard]] core::Result<std::string> Body(const QUrl& url) const {
    const auto body = bodies.find(url.toString().toStdString());
    if (body == bodies.end()) {
      return core::MakeError(core::ErrorCode::kNotFound,
                             "cannot download " + url.toString().toStdString());
    }
    return body->second;
  }

  static std::string Url(core::RateFeed feed) {
    return std::string(core::RateFeedUrl(feed));
  }

  std::map<std::string, std::string> bodies{
      {Url(core::RateFeed::kEcb), std::string(core::test::kEcbFeed)},
      {Url(core::RateFeed::kCbr), std::string(core::test::kCbrFeed)},
  };
  bool answer_later = false;
  std::vector<RateDownloader::FetchDone> pending;
  QStringList requested;
};

class RateDownloaderTest : public RatesUiTest {
 protected:
  RateDownloaderTest() {
    AddCurrency(kEur);
    AddCurrency(kUsd);
    AddCurrency(kKzt);
  }

  FakeTransport transport_;
  RateDownloader downloader_{services_.rate_update_service(),
                             transport_.Fetch(), Today};
  QSignalSpy updated_{&downloader_, &RateDownloader::updated};
};

TEST_F(RateDownloaderTest, FetchesWhatTheServiceNamesAndStoresIt) {
  downloader_.refreshStatus();
  EXPECT_EQ(downloader_.statusText(), u"Rates have not been downloaded yet."_s);

  downloader_.update();

  // USD is in the ECB feed; KZT only in the CBR's, quoted in RUB.
  EXPECT_EQ(transport_.requested,
            (QStringList{
                QString::fromUtf8(core::RateFeedUrl(core::RateFeed::kEcb)),
                QString::fromUtf8(core::RateFeedUrl(core::RateFeed::kCbr)),
            }));
  EXPECT_EQ(updated_.count(), 1);
  EXPECT_FALSE(downloader_.busy());
  EXPECT_EQ(downloader_.resultText(),
            u"3 new rates.\n"
            "Added currencies the rates are quoted in: RUB."_s);
  EXPECT_EQ(downloader_.statusText(),
            u"ECB: updated 7 Dec 2026\nCBR: updated 7 Dec 2026"_s);
  EXPECT_TRUE(services_.rates()->GetLatest(kKzt, Today()).value());
}

TEST_F(RateDownloaderTest, OneUpdateAtATime) {
  transport_.answer_later = true;
  const QSignalSpy changed(&downloader_, &RateDownloader::changed);

  downloader_.update();
  downloader_.update();  // ignored: the first one is still running

  EXPECT_TRUE(downloader_.busy());
  EXPECT_GE(changed.count(), 1);
  ASSERT_EQ(transport_.pending.size(), 1U);

  transport_.pending.at(0)(transport_.Body(transport_.requested.at(0)));
  ASSERT_EQ(transport_.pending.size(), 2U);  // now the CBR
  transport_.pending.at(1)(transport_.Body(transport_.requested.at(1)));

  EXPECT_FALSE(downloader_.busy());
  EXPECT_EQ(updated_.count(), 1);
}

TEST_F(RateDownloaderTest, AFailedDownloadIsShownNotAnError) {
  transport_.bodies.erase(std::string(core::RateFeedUrl(core::RateFeed::kEcb)));

  downloader_.update();

  EXPECT_EQ(updated_.count(), 1);  // the CBR's rates were stored
  const QStringList status = downloader_.statusText().split(u'\n');
  ASSERT_EQ(status.size(), 2);
  EXPECT_TRUE(status.at(0).startsWith(u"ECB: the last download failed: "_s))
      << status.at(0).toStdString();
  EXPECT_EQ(status.at(1), u"CBR: updated 7 Dec 2026"_s);
}

TEST_F(RateDownloaderTest, OnStartOnlyIfNothingWorkedToday) {
  downloader_.updateIfDue();
  EXPECT_EQ(transport_.requested.size(), 2);

  downloader_.updateIfDue();  // the same day: nothing to do

  EXPECT_EQ(transport_.requested.size(), 2);
  EXPECT_EQ(updated_.count(), 1);
}

// --- A currency's page ------------------------------------------------------

class RateEditorTest : public RatesUiTest {
 protected:
  RateEditorTest() {
    AddCurrency(kEur);
    AddCurrency(kUsd);
    AddCurrency(kUsdt);
  }

  RateEditor editor_{services_.currencies(), services_.rates(),
                     services_.rate_service(), Today};
  QSignalSpy saved_{&editor_, &RateEditor::saved};
};

TEST_F(RateEditorTest, AddsAManualRateForToday) {
  editor_.open(u"USDT"_s);

  EXPECT_EQ(editor_.code(), u"USDT"_s);
  EXPECT_FALSE(editor_.root());
  EXPECT_EQ(editor_.quoteChoices(), (QStringList{"EUR"_L1, "USD"_L1}));
  // No rate yet: 1 unit in EUR.
  EXPECT_EQ(editor_.quote(), u"EUR"_s);
  EXPECT_EQ(editor_.units(), u"1"_s);
  EXPECT_FALSE(editor_.valid());

  editor_.setQuote(u"USD"_s);
  editor_.setValue(u"0,9995"_s);
  ASSERT_TRUE(editor_.valid());
  ASSERT_TRUE(editor_.addRate()) << editor_.errorText().toStdString();

  EXPECT_EQ(saved_.count(), 1);
  EXPECT_TRUE(editor_.value().isEmpty());
  ASSERT_EQ(editor_.history().size(), 1);
  const QVariantMap row = editor_.history().at(0).toMap();
  EXPECT_EQ(row.value(u"dateText"_s).toString(), u"7 Dec 2026"_s);
  EXPECT_EQ(row.value(u"rateText"_s).toString(), u"1 USDT = 0.9995 USD"_s);
  EXPECT_EQ(row.value(u"originText"_s).toString(), u"manual"_s);
  // The next rate starts like this one.
  EXPECT_EQ(editor_.quote(), u"USD"_s);
}

TEST_F(RateEditorTest, ChangesTheRateSource) {
  editor_.open(u"USDT"_s);
  EXPECT_EQ(editor_.rateSource(), static_cast<int>(core::RateSource::kAuto));
  EXPECT_EQ(editor_.rateSourceNames().size(), 5);

  editor_.setRateSource(static_cast<int>(core::RateSource::kManual));

  EXPECT_EQ(saved_.count(), 1);
  EXPECT_EQ(services_.currencies()->Get(kUsdt).value().rate_source(),
            core::RateSource::kManual);
}

TEST_F(RateEditorTest, RefusesWhatTheCoreRefuses) {
  editor_.open(u"USDT"_s);
  editor_.setQuote(u"USD"_s);
  editor_.setValue(u"0.9995"_s);
  ASSERT_TRUE(editor_.addRate());

  // USD in USDT would be a cycle: USDT's rate leads to USD.
  editor_.open(u"USD"_s);
  editor_.setQuote(u"USDT"_s);
  editor_.setValue(u"1"_s);
  EXPECT_FALSE(editor_.addRate());
  EXPECT_FALSE(editor_.errorText().isEmpty());
  EXPECT_TRUE(editor_.history().isEmpty());

  editor_.setQuote(u"EUR"_s);
  editor_.setValue(u"1.123456789"_s);  // 9 decimals
  EXPECT_FALSE(editor_.addRate());
  editor_.setValue(u"1.08"_s);
  editor_.setUnits(u"0"_s);
  EXPECT_FALSE(editor_.addRate());
  EXPECT_EQ(saved_.count(), 1);
}

TEST_F(RateEditorTest, TheRootHasNoRate) {
  editor_.open(u"EUR"_s);

  EXPECT_TRUE(editor_.root());
  EXPECT_TRUE(editor_.errorText().isEmpty());

  editor_.setRateSource(static_cast<int>(core::RateSource::kEcb));
  EXPECT_FALSE(editor_.errorText().isEmpty());
  EXPECT_EQ(saved_.count(), 0);
}

}  // namespace
}  // namespace mymoney::ui::test
