#ifndef MYMONEY_TESTS_CORE_RATE_FEED_SAMPLES_H_
#define MYMONEY_TESTS_CORE_RATE_FEED_SAMPLES_H_

// Feeds as the ECB and the CBR serve them (ADR-0020), shortened to a few
// currencies, and builders for variations. The values match the conversion
// tests: 1 EUR = 1.0801 USD, 1 EUR = 90.2736 RUB, 100 KZT = 18.2363 RUB.

#include <format>
#include <string>
#include <string_view>

namespace mymoney::core::test {

// eurofxref-daily.xml: UTF-8, tabs, attributes in single quotes.
inline constexpr std::string_view kEcbFeed =
    R"xml(<?xml version="1.0" encoding="UTF-8"?>
<gesmes:Envelope xmlns:gesmes="http://www.gesmes.org/xml/2002-08-01" xmlns="http://www.ecb.int/vocabulary/2002-08-01/eurofxref">
	<gesmes:subject>Reference rates</gesmes:subject>
	<gesmes:Sender>
		<gesmes:name>European Central Bank</gesmes:name>
	</gesmes:Sender>
	<Cube>
		<Cube time='2026-12-04'>
			<Cube currency='USD' rate='1.0801'/>
			<Cube currency='JPY' rate='173.95'/>
			<Cube currency='GBP' rate='0.83965'/>
			<Cube currency='CHF' rate='0.9362'/>
			<Cube currency='IDR' rate='17852.43'/>
		</Cube>
	</Cube>
</gesmes:Envelope>
)xml";

// XML_daily.asp: windows-1251, one line, decimal commas. The names are
// "Австралийский доллар", "Евро", ... in windows-1251 bytes.
inline constexpr std::string_view kCbrFeed =
    "<?xml version=\"1.0\" encoding=\"windows-1251\"?>"
    "<ValCurs Date=\"05.12.2026\" name=\"Foreign Currency Market\">"
    "<Valute ID=\"R01010\"><NumCode>036</NumCode><CharCode>AUD</CharCode>"
    "<Nominal>1</Nominal><Name>\xC0\xE2\xF1\xF2\xF0\xE0\xEB\xE8\xE9\xF1\xEA\xE8"
    "\xE9 \xE4\xEE\xEB\xEB\xE0\xF0</Name><Value>54,7310</Value>"
    "<VunitRate>54,731</VunitRate></Valute>"
    "<Valute ID=\"R01239\"><NumCode>978</NumCode><CharCode>EUR</CharCode>"
    "<Nominal>1</Nominal><Name>\xC5\xE2\xF0\xEE</Name><Value>90,2736</Value>"
    "<VunitRate>90,2736</VunitRate></Valute>"
    "<Valute ID=\"R01280\"><NumCode>360</NumCode><CharCode>IDR</CharCode>"
    "<Nominal>10000</Nominal><Name>\xD0\xF3\xEF\xE8\xE9</Name>"
    "<Value>52,4815</Value><VunitRate>0,00524815</VunitRate></Valute>"
    "<Valute ID=\"R01335\"><NumCode>398</NumCode><CharCode>KZT</CharCode>"
    "<Nominal>100</Nominal><Name>\xD2\xE5\xED\xE3\xE5</Name>"
    "<Value>18,2363</Value><VunitRate>0,182363</VunitRate></Valute>"
    "<Valute ID=\"R01235\"><NumCode>840</NumCode><CharCode>USD</CharCode>"
    "<Nominal>1</Nominal><Name>\xC4\xEE\xEB\xEB\xE0\xF0 \xD1\xD8\xC0</Name>"
    "<Value>83,3800</Value><VunitRate>83,38</VunitRate></Valute>"
    "</ValCurs>";

// An ECB feed of one day with the given <Cube currency=... rate=.../> rows.
inline std::string EcbFeed(std::string_view time, std::string_view cubes) {
  return std::format(
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<gesmes:Envelope xmlns:gesmes=\"http://www.gesmes.org/xml/2002-08-01\">"
      "<Cube><Cube time='{}'>{}</Cube></Cube></gesmes:Envelope>",
      time, cubes);
}

inline std::string EcbRate(std::string_view code, std::string_view rate) {
  return std::format("<Cube currency='{}' rate='{}'/>", code, rate);
}

// A CBR feed of one day ("05.12.2026") with the given <Valute> rows.
inline std::string CbrFeed(std::string_view date, std::string_view rows) {
  return std::format(
      "<?xml version=\"1.0\" encoding=\"windows-1251\"?>"
      "<ValCurs Date=\"{}\" name=\"Foreign Currency Market\">{}</ValCurs>",
      date, rows);
}

inline std::string CbrRate(std::string_view code, std::string_view nominal,
                           std::string_view value) {
  return std::format(
      "<Valute ID=\"R0\"><CharCode>{}</CharCode><Nominal>{}</Nominal>"
      "<Name>?</Name><Value>{}</Value></Valute>",
      code, nominal, value);
}

}  // namespace mymoney::core::test

#endif  // MYMONEY_TESTS_CORE_RATE_FEED_SAMPLES_H_
