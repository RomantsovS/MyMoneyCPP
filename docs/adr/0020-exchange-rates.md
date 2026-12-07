# ADR-0020: Exchange rates and balances in a chosen currency (M7a)

- **Status:** Accepted · 2026-12-07 (proposed 2026-10-27)
- **Plan items:** D21, M7a
- **Supersedes:** ADR-0009 (proposed; its rules are kept below where still valid)
- **Builds on:** ADR-0004 (multi-currency), ADR-0007 (SQLite), ADR-0012 (domain model),
  ADR-0013 (storage), ADR-0014 (CLI), ADR-0016 (UI)

## Context

M7 is split into M7a–M7f (plan, 2026-10-27): **M7a** brings exchange rates and the current
balances in a chosen currency; M7b–M7e add the old app's features the import (M8) needs —
rates in transfers, a balance check, refunds, debts, joint expenses, labels; M7f is the
income/expense report (per currency, no conversion — ADR-0004). The accounts use **RUB, EUR, USD, KZT and USDT**. No single source has all of them:
the ECB (EUR-quoted) has USD but no RUB (since 2022) and no KZT; the CBR (RUB-quoted) has
RUB, KZT, EUR and USD; nobody official publishes USDT. Today a currency code must be exactly
three letters, so USDT cannot even be created.

The old app had a currencies window: the list of currencies with an on/off download switch
each, the last rate and its date, and a button to download. MyMoney needs the same
abilities, not necessarily the same window.

## Decision

1. **Sources, per currency:** each currency has a **rate source**: *Auto* (the default),
   *ECB*, *CBR*, *Manual* or *Off*.
   - *Auto* takes the **ECB** rate if the ECB feed has the currency, otherwise the **CBR**
     rate if the CBR feed has it, otherwise the currency needs manual rates. With today's
     currencies: USD → ECB; RUB and KZT → CBR; USDT → manual (entered against USD).
   - *ECB* / *CBR* use only that feed (if it lacks the currency, the Currencies page says
     so). A user who wants the CBR's own USD/RUB rate sets USD to *CBR*.
   - *Manual*: rates are only entered by hand.
   - *Off*: nothing is downloaded and no rate is expected (no "old rate" mark); rates
     already stored are kept and still used.

   ECB first keeps the app general rather than tied to one country: EUR is the root and the
   ECB's reference rates are the default; the CBR fills in the currencies the ECB lacks.
2. **A rate connects a currency to its quote currency.** One rate per currency and day,
   stored exactly as published: *currency*, *date*, *quote currency*, *units* (how many
   units of the currency the value is for), *value* (integer, scale 10⁸), the published
   *direction* (ECB: "1 EUR = 1.0823 USD"; CBR: "100 KZT = 17.1234 RUB" → units 100, value
   17.12340000) and the *source* (`ecb`, `cbr`, `manual`). Keeping the units makes this
   lossless for every currency of both feeds: the CBR quotes some per 10 000 or 1 000 000
   units (IDR, IRR), and dividing those down to one unit would not fit 8 decimals. RUB is
   linked to the EUR world by the CBR's EUR rate, stored as RUB's rate ("1 EUR = x RUB"). A
   download never overwrites a manual rate.
3. **Conversion:** every currency is followed up its chain of quote currencies — for each
   step the **latest rate on or before** the date (ADR-0009), whatever its source — to the
   root (EUR); two currencies convert through their common root (e.g. KZT → RUB → EUR →
   USD). A chain that does not reach the root means "no rate". A manual rate or a source
   change that would create a cycle is refused.
4. **Exact arithmetic:** integers only. Intermediate products need 128 bits (`amount ×
   rate` exceeds `int64`), and MSVC has no `__int128`, so `core` gets a small tested
   multiply-then-divide helper. Each step of a chain keeps 6 extra digits; the result is
   rounded **once**, half away from zero, to the target's minor units.
5. **Balances in a chosen currency:** each currency's total is converted and the results
   are summed. A missing rate is **never 0**: that currency's total stays unconverted and is
   named, and the converted total is marked incomplete ("≈ 12 345.67 EUR, without USDT — no
   rate").
6. **Schema:** currency codes are 3 to 5 letters A–Z (USDT; ISO codes stay valid).
   Migration `0004` rebuilds the `currency` table with the new `CHECK` and a `rate_source`
   column, and adds the `exchange_rate` table and a `setting` table (key → value).
7. **Settings live in the database**, in the `setting` table, read and written through a
   repository interface in `core`: the display currency now, the download-on-start switch
   later (plan, *Later*). They are part of the database file, so the backup (M9) keeps them
   and the CLI sees them. `QSettings` is left for what belongs to one device (e.g. a window
   size).
8. **Downloading — the rules in `core`, Qt Network only as transport.** A
   `RateUpdateService` in `core` (pure C++, no I/O):
   - decides what is needed: the currencies of the active accounts and the display
     currency whose source is *Auto*, *ECB* or *CBR*, plus the quote currencies their
     chains need; from that, which feeds (URLs) to fetch;
   - takes each fetched feed as text, parses it with small hand-written parsers for exactly
     these two formats (tested with saved responses; the CBR's windows-1251 only affects
     currency names, which are skipped; its decimal comma is handled) and stores the rates
     according to each currency's source.

   The Qt app fetches the URLs the service names with `QNetworkAccessManager` and passes
   the bodies back; it holds no rules (a thin class in `src/ui`). When: on app start if no
   download succeeded today (asynchronously; a failure shows a status line, not a dialog),
   and with **Update**. Downloading on start is always on in M7a; the setting to turn it
   off comes with the settings page. Only the latest published rates — the history comes
   with the import (M8).
9. **HTTPS on Android:** KDAB's prebuilt OpenSSL for Android (`android_openssl`), pinned
   with CMake `FetchContent`, packaged into the APK. Windows uses Schannel, Linux the
   system's OpenSSL.
10. **CLI (no HTTP):** `rate list`, `rate set` (a manual rate), `rate import <file.xml>` (an
    ECB or CBR file fetched with e.g. `curl`, through the same `RateUpdateService`),
    `currency set <code> --rates auto|ecb|cbr|manual|off`, and converted totals with
    `--in <currency>` where balances are listed.
11. **UI:**
    - **Accounts page:** under the per-currency totals, one line "≈ total in the display
      currency"; a tap chooses the display currency (stored in `setting`).
    - **Currencies page** (`⋮` menu), in place of the old app's currencies window: one row
      per currency with its latest rate as published, the source and date, and its rate
      source; a rate older than 7 days is marked (not for *Off*). A status line shows the
      last successful download per feed and the last error; **Update** downloads now;
      **Add currency** opens the existing currency form.
    - **A currency's page** (tap a row): its recent rates, adding a manual rate, and
      choosing its rate source.
12. **Tests:** the arithmetic helper, rounding, chains, missing rates and cycles in `core`;
    the source rules and the "what to fetch" plan of `RateUpdateService`; both parsers
    against saved feeds; the rate, currency and setting repositories in the contract tests
    (fake + SQLite), including migration 0004 on an existing database; the new CLI
    commands; the display total and the Currencies page models in `mymoney_ui_tests`. No
    test touches the network.

## Alternatives considered

- **CBR first** (RUB as the root, ECB only for what the CBR lacks): USD ↔ RUB and KZT ↔ USD
  would use one source and one day, and the old app's RUB-quoted history would fit as it
  is. Rejected (2026-12-07): it ties the app to Russia; the app is meant as a general one.
  The per-currency source gives the same result for the currencies a user chooses.
- **On/off download switches per currency** (the old app's currencies window): replaced by
  the rate source, whose *Off* is that switch, while *ECB* / *CBR* / *Manual* also choose
  where the rate comes from.
- **A Qt-free HTTP layer** (libcurl or cpp-httplib in a new `src/net`, usable by the CLI
  too): rejected — TLS would be ours on every platform (cross-compiling curl with OpenSSL
  for Android, Android's certificate store, a thread so the UI does not block). Qt Network
  already solves that, and it is only a transport: every rule is in `core`. CLI downloads
  can come later behind the same service.
- **`QSettings` for the display currency** (proposed 2026-10-27): rejected — on Android it
  is stored outside the database file, so the backup would miss it and the CLI could not
  see it.

## Consequences

- All five currencies get rates with no configuration (*Auto*); adding a currency later
  needs none either.
- With *Auto*, a pair from different sources converts through EUR, so USD ↔ RUB is the
  ECB × CBR cross rate, not the CBR's own USD rate: about 0.2% apart (feeds of
  2026-12-04/05: 1 USD = 83.58 RUB through EUR, 83.38 RUB at the CBR), and the two sources
  publish on different days. Accepted as the default for a general app; setting USD to
  *CBR* removes the difference. M7b pre-fills a transfer's rate the same way and lets the
  user change it.
- The old app's rate history is RUB-quoted. How it is mapped onto the EUR-rooted chains is
  decided with the import (D15, M8).
- Changing the display currency or a rate source never changes stored rates or operations.
- Qt stays in the frontend: `core` and `storage` remain pure C++, and the network code is
  only a transport.
- New dependencies: Qt Network (the Qt app only) and `android_openssl` (Android, a few MB).
- A source dropping a currency (as the ECB dropped RUB) moves an *Auto* currency to the
  next source on the next download, without a code change.
- The income/expense report (M7f) stays per currency; balance history (later) reuses the
  rates and the chain rule.
