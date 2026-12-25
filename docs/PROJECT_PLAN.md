# MyMoney — Project Plan and System Design

> **Status:** draft v0.17 · 2026-12-09
> **Type:** personal learning project
>
> This document is a *living plan*. Update it when a decision is made or a milestone is finished.
> Every decision has an ID (`D1`, `D2`, …) — section 11 lists them all.
> Accepted decisions are recorded as ADRs in [`docs/adr/`](adr/).

---

## 0. How we work

**The rule of this project: design first, then code.** Claude writes the code, but only
after the design of that piece has been discussed and agreed. No code without an agreed design.
For every milestone (or bigger feature):

1. **Discuss** — Claude presents the design options and trade-offs; you ask questions and decide.
2. **Record** — the decision goes into an ADR in `docs/adr/` and its status into section 11.
3. **Implement** — Claude writes the code in small, reviewable steps on a milestone branch.
4. **Explain** — Claude walks you through the important parts; you should be able to explain
   every part yourself. If something is unclear, it is discussed before moving on.
5. **Verify** — you build and run it on the targets; tests must pass.
6. **Merge** — you review the diff and merge (or ask Claude to commit/merge).

---

## 1. Description

**MyMoney** is a personal finance tracker: it records income, expenses and transfers between
your accounts (cash, bank cards, savings — in different currencies), shows balances, and
reports where the money goes by category and period.

It replaces a personal finance app built on 1C:Enterprise and used daily since 2012.
The new version is a native C++ application: a **Qt Quick UI on Android** (main use) and
a **command-line interface on PC**, sharing the same pure C++ core. The full history
since 2012 is migrated from the old app.

### 1.1 Goals

**Product goals**

- Replace the old app for daily use: adding an expense on the phone takes < 10 seconds.
- Keep all data local, in a single file that you own and can back up.
- Migrate the full history since 2012.

**Learning goals** (equally important — this is why the project exists)

| Area | What you want to learn |
|---|---|
| Modern C++ | C++23 value types, `std::chrono`, `std::expected`, ranges, templates, RAII, testing |
| Data | SQL, SQLite and its C API, schema design, migrations, transactions |
| Architecture | layers, interfaces, dependency injection, ADRs |
| Qt Quick / QML | declarative UI, bindings, Qt Quick Controls, navigation, touch UI |
| Qt ↔ C++ integration | `QObject`, properties, signals/slots, `QML_ELEMENT`, list models |
| Build | modern CMake, Qt CMake API, presets, `FetchContent`, multi-platform builds |
| Android | deployment, APK signing, app storage, debugging on device |
| Engineering | git workflow, GoogleTest, code review, clang-format/clang-tidy, CI |

### 1.2 Non-goals (at least for v1)

- No publishing to Google Play, no other users.
- No automatic bank synchronization.
- No cloud server. Sync between devices is a *later* topic (D14).
- No iOS / macOS.
- No budgets (never used in the old app).

---

## 2. Target platforms

| Platform | Frontend | Role | Kit / toolchain | Device |
|---|---|---|---|---|
| **Android arm64** | Qt Quick UI | main daily use | `Qt 6.12.1 for Android arm64-v8a` | physical Pixel 6 (Android 17, API 37) |
| Android x86_64 | Qt Quick UI | fast testing on PC | `Qt 6.12.1 for Android x86_64` | emulators `Emulator_Pixel6`, `Emulator_Pixel6_Gestures` (API 37) |
| **Windows x64** | CLI + Qt Quick UI | main *development* platform | MSVC (VS 2026) + Qt 6.12.1 | local PC |
| **Linux x64** | CLI + Qt Quick UI | portability | GCC 15 + Qt 6.12 in WSL (Ubuntu 26.04 LTS) | WSL / WSLg |

Android: Qt 6.12 defaults — **minSdk 28** (Android 9), **targetSdk 37** (Android 17). Kept as is.

**UI rule:** the Qt Quick UI is designed **phone-first** (portrait, touch, about 400 × 850 dp).
On the desktop it runs in a phone-sized window.

---

## 3. Feature scope

### 3.1 MVP (v1.0) — "can replace the old app"

- **Accounts** — create / edit / archive; each account has one currency.
- **Categories** — expense and income categories; root-level *groups* hold categories,
  only categories hold operations (max depth 2, ADR-0015).
- **Operations** — expense, income, transfer between accounts (also cross-currency, with the
  exchange rate shown and editable in the form); a warning when an account would go below
  zero.
- **Refunds** — money back for an expense (e.g. a returned ticket) reduces that expense on
  the refund's date, linked to the original; balances are correct on every day.
- **People and debts** — a person's debt is an account per person and currency; lending,
  borrowing and repaying are transfers (decided 2026-10-27).
- **Joint expenses** — one expense shared with people: the payer's account pays the total,
  the others' shares go to their debt accounts; the category report counts only your share.
- **Labels** — tags on operations (e.g. "vacation 2026.08") from a label catalogue; filter in
  the journal and the report (moved into the MVP 2026-10-27: the old app's history has them).
- **Journal** — list of operations, filter by period / account / category / label.
- **Income & expense report** — by category hierarchy, **per currency**;
  filters: currency, category, account, date range.
- **Balances** — current balance per account, and in a chosen currency **with conversion**
  (exchange rates — D21).
- **Exchange rates** — downloaded from a public source for a configurable list of currencies,
  manually or automatically on app start; manual entry as a fallback.
- **Import** of the full history from the old app.
- **Backup** — export / import of the database file.
- **CLI** on PC for all of the above (except backup UI).

### 3.2 Later

- **Balance history** in a chosen currency (not MVP — decided 2026-10-16).
- **Account tags** — user-defined tags on accounts (e.g. "liquid") for grouping and totals.
  There is deliberately no fixed account type: the name says what an account is.
- Charts (Qt Graphs).
- Recurring / planned operations.
- Search.
- App lock with PIN / biometrics.
- Sync between phone and PC (D14).

---

## 4. System design

### 4.1 Architecture overview

Layers, each a separate CMake target. A target can only include headers of targets it links
to, so the compiler *enforces* the dependency rules.

```mermaid
flowchart TB
    subgraph frontends["Frontends (composition roots)"]
        cli["mymoney_cli — pure C++<br/>Windows, Linux"]
        app["mymoney_app — Qt Quick<br/>Android, Windows, Linux"]
    end
    subgraph ui["mymoney_ui — Qt (QML module MyMoney.UI)"]
        qml["QML pages & components"]
        vm["C++ list models & controllers"]
    end
    subgraph storage["mymoney_storage — pure C++ + SQLite"]
        repo["repository implementations"]
        sqlw["own SQLite C++ wrapper"]
        mig["schema migrations"]
    end
    subgraph core["mymoney_core — pure C++23"]
        dom["domain: Money, Account, Category,<br/>Operation, Movement, ExchangeRate"]
        svc["services: post operation, balances,<br/>reports, currency conversion"]
        ifc["repository interfaces"]
    end
    sqlite[("SQLite<br/>amalgamation")]

    cli --> svc
    cli --> repo
    app --> ui
    app --> repo
    qml --> vm
    vm --> svc
    svc --> dom
    svc --> ifc
    repo -. implements .-> ifc
    repo --> sqlw
    sqlw --> sqlite
```

**Dependency rule:** arrows point *inward*. `core` depends on nothing but the C++ standard
library. `storage` depends on `core` and SQLite. `ui` depends on `core` and Qt. `storage` and
`ui` never depend on each other. Only the two composition roots (`cli`, `app`) know all layers
and connect them.

**Qt is used only in `ui` and `app`** (ADR-0002, ADR-0007). `core`, `storage`, `cli` and
their unit tests build without Qt; only `mymoney_ui_tests` needs Qt (ADR-0016).

### 4.2 Layer responsibilities

| Layer | Contains | Must NOT contain | Tested by |
|---|---|---|---|
| **core** | value types (`Money`, `CurrencyCode`), entities, business rules (operation shapes, category depth, archived accounts), repository *interfaces*, services (posting, balances, reports, conversion) | SQL, Qt, file paths, I/O | GoogleTest with in-memory fake repositories |
| **storage** | SQLite C++ wrapper (connection, statements, transactions), repository implementations, migrations | business rules, Qt | GoogleTest against SQLite `:memory:` |
| **importer** | reading the old app's backup XML, mapping its documents to drafts by its posting rules, the register replay check (ADR-0026) | SQL, Qt, file paths | GoogleTest with synthetic XML and the in-memory fakes |
| **cli** | command parsing, text output, the import command | business rules, SQL | GoogleTest for parsing; manual use |
| **ui** | QML; C++ list models and form controllers that call services; thin transports for `core` (the rate download with Qt Network, ADR-0020) | SQL, business rules | `mymoney_ui_tests` (ADR-0016) |
| **app** | `main()`: open DB, create services, start QML engine | anything else | — |

### 4.3 Domain model

Ledger model **B — operations and movements** ([ADR-0006](adr/0006-ledger-model-operations-and-movements.md)).

```mermaid
erDiagram
    CURRENCY  ||--o{ ACCOUNT       : "denominated in"
    CURRENCY  ||--o{ EXCHANGE_RATE : "has"
    ACCOUNT   ||--o{ MOVEMENT      : "has"
    CATEGORY  ||--o{ MOVEMENT      : "classifies"
    CATEGORY  ||--o{ CATEGORY      : "parent of"
    OPERATION ||--|{ MOVEMENT      : "posts"

    CURRENCY      { text code PK "ISO 4217" int minor_digits "2 for cents" }
    ACCOUNT       { int id PK  text name  text currency FK  bool archived }
    CATEGORY      { int id PK  text name  int kind "expense or income"  int parent_id FK  bool is_group }
    OPERATION     { int id PK  date date  int type "expense, income, transfer"  text comment }
    MOVEMENT      { int id PK  int operation_id FK  int account_id FK  int category_id FK "nullable"  int amount_minor "signed" }
    EXCHANGE_RATE { date date  text currency FK  int rate_scaled "exact, vs base currency" }
```

| Operation type | Movements |
|---|---|
| expense | 1 — negative, expense category |
| income | 1 — positive, income category |
| transfer | 2 — negative on source, positive on target, no category; different currencies → independent amounts |

- **Balance** of an account at a date = sum of its movements up to that date.
- **Converted balance** = balance × rate of that date (latest rate on or before it) —
  [ADR-0009](adr/0009-exchange-rates-for-balance-reports.md), *proposed*.
- **Income/expense report** = sums of movements grouped by category tree and currency.
- Tables and columns: migrations `0001`–`0003` (ADR-0013, ADR-0015).

### 4.4 Data storage

[ADR-0007](adr/0007-sqlite-with-own-cpp-wrapper.md): **SQLite** (amalgamation, pinned version),
accessed through an **own C++23 wrapper** over the C API. No Qt SQL.

- **Wrapper:** RAII types for the connection, prepared statements and transactions;
  type-safe parameter binding with variadic templates; errors as `std::expected`.
- **File location:** chosen by the frontend and passed to `storage` as a path.
  The Qt app uses `QStandardPaths::AppLocalDataLocation` (Android: app-private storage);
  the CLI uses a command-line option or the same per-user path (ADR-0014, ADR-0016).
- **Migrations:** numbered SQL scripts; schema version in `PRAGMA user_version`;
  applied in one transaction on startup (D7).
- **Integrity:** `PRAGMA foreign_keys = ON`; posting an operation is one SQL transaction.
- **Money:** `INTEGER` minor units. **Never** `REAL`/`double`. Exchange rates: exact
  integer-scaled values.
- **Settings:** user preferences (the display currency, later the settings page) are rows
  of a `setting` table, so the database backup keeps them and the CLI sees them
  (ADR-0020). `QSettings` only for what belongs to one device.

### 4.5 QML ↔ C++ integration

- C++ types registered with `QML_ELEMENT` / `QML_SINGLETON` and `qt_add_qml_module`.
  No `setContextProperty`.
- Lists: C++ classes derived from `QAbstractListModel`, filled from `core` services.
- Forms: controller objects with `Q_PROPERTY`s, a `valid` property and `Q_INVOKABLE save()`.
- Services created in `app/main.cpp` and injected (D12).
- Conversions at the border: `std::string` (UTF-8) ↔ `QString`,
  `std::chrono::year_month_day` ↔ `QDate`, `Money` → formatted text with `QLocale`.

### 4.6 Cross-cutting concerns

| Concern | Approach |
|---|---|
| **Code style** | Google C++ Style Guide — [ADR-0008](adr/0008-google-cpp-style.md); clang-format + clang-tidy |
| **Errors** | no exceptions; `std::expected<T, Error>`; assertions for broken invariants (ADR-0008) |
| **Money** | `Money { int64 minor units; CurrencyCode }`; arithmetic only within one currency |
| **Dates** | business date = calendar date without time zone (`std::chrono::year_month_day`); technical timestamps in UTC |
| **Text** | `std::string` with UTF-8; MSVC builds with `/utf-8` |
| **Logging** | `core`/`storage`: a small logging interface (D23); `ui`: Qt logging categories → `adb logcat` on Android |
| **Localization** | UI strings in `qsTr()` from the start (D19) |

### 4.7 Old app → new app (orientation only)

The design is chosen on its own merits, not copied from the old app. This table only helps
to map familiar concepts:

| 1C:Enterprise | MyMoney |
|---|---|
| Configuration (metadata) | SQL schema + migrations |
| Catalog | table + entity (`Account`, `Category`) |
| Document | `Operation` |
| Posting | `OperationService::Post()` in one DB transaction |
| Accumulation register | `movement` table + sums |
| Information register (rates) | `exchange_rate` table |
| Common module | services in `core` |

---

## 5. Development environment and tools

Installed and verified (2026-10-12/13); the work moved to a second PC on 2026-11-30, and the
versions below are the ones there (the first PC's versions are in brackets):

| Tool | Version | Purpose |
|---|---|---|
| Windows 11 | 10.0.26200 | host OS — all development happens here |
| Qt | **6.12.1** [6.12.0] (MSVC 2022 x64, Android arm64/x86_64; MinGW, armv7, x86 installed but unused) | UI framework |
| Qt Creator | **21.0.0** [20.0.2] | IDE, debugger, Android deployment |
| MSVC | Visual Studio Community 2026 (18.12, MSVC 19.52) [18.1] | desktop compiler |
| CDB | Windows Kits 10 | desktop debugger |
| CMake / Ninja (Windows) | **3.30.5** / **1.12.1** from the Qt installer (`C:\Qt\Tools`) — used by Qt Creator. Visual Studio also bundles CMake **4.3.1**. None of them is on `PATH`. The project uses Qt's CMake; minimum 3.30 (ADR-0011) | build system |
| JDK | Temurin 17.0.21 [17.0.20] | Android build (Gradle) |
| Android SDK | platform 37, build-tools 37.0.0, cmdline-tools 23.0, emulator 37.3.10 | Android build & run |
| Android NDK | **30.0.16248370** (clang 21, libc++; the NDK Qt 6.12.1 is built with) [27.2.12479018] | Android C++ compiler |
| Android emulator | AVDs `Emulator_Pixel6` (3-button navigation; renamed from `Pixel6` 2026-10-25) and `Emulator_Pixel6_Gestures` (gestures), Pixel 6 profile, API 37 Google Play image, x86_64, host GPU, WHPX | testing on PC |
| Git | 2.56 [2.54] · GitHub `RomantsovS/MyMoneyCPP` | version control |
| WSL2 | **Ubuntu 26.04.1 LTS** (distro `Ubuntu-26.04`), systemd, WSLg; Git 2.53, GCC **15.2**, CMake **4.2.3**, Ninja 1.13.2. First PC: installed 2026-10-16 (replaces 24.04). Second PC: WSL 3.0.5, installed 2026-12-08, default user root; `linux-noui-debug` builds and all 316 tests pass (M7b) | Linux builds |

To set up later:

| Tool | When | Purpose |
|---|---|---|
| `.clang-format`, `.clang-tidy` | M0 | formatting, naming, static analysis (ADR-0008) |
| `qmllint`, `qmlformat` | M4 | QML checks (in `C:\Qt\6.12.1\msvc2022_64\bin`) |
| DB Browser for SQLite *(optional)* | M2 | inspect the database file |
| Build tools + Qt 6.12 in WSL (Ubuntu 26.04) | M10 | Linux build |

> **Lesson from the setup:** Android tooling breaks when versions drift
> (cmdline-tools 23 vs Qt Creator 18 — QTCREATORBUG-34917).
> Keep the versions in `README.md`, so the environment can be rebuilt.

---

## 6. Dependencies

**Principle:** Qt only for the UI. Every third-party library is a decision with a cost
(build on all platforms, Android cross-compile, updates).

| Dependency | Used by | How it is obtained |
|---|---|---|
| C++23 standard library | all | toolchain |
| **SQLite** (amalgamation) | `storage` | CMake `FetchContent` of the amalgamation, pinned by its SHA3-256 hash (ADR-0013) |
| **GoogleTest / GoogleMock** | tests | CMake `FetchContent`, pinned tag (ADR-0003) |
| Command-line parser | `cli` | none: hand-written instead (D22, ADR-0014) |
| Qt Core, Qml, Quick, Quick Controls | `ui`, `app` | Qt installer |
| Qt Network | `ui` (rate download, transport only — ADR-0020) | Qt installer |
| `android_openssl` (KDAB) | `app` on Android (HTTPS) | CMake `FetchContent`, pinned (ADR-0020) |
| Qt Graphs *(later)* | `ui` | Qt installer |
| Qt Linguist tools *(later)* | `ui` | Qt installer |

No package manager (vcpkg / Conan) — not needed for this small set.

---

## 7. Project directory hierarchy

```
MyMoney/
├── CMakeLists.txt            # top level: project(VERSION), options, pure C++ part, then Qt part
├── CMakePresets.json         # command-line presets: windows/linux, debug/release, no-UI
├── CMakeUserPresets.json     # local only (git-ignored): Qt path of this machine
├── README.md                 # what it is, how to build, exact tool versions
├── .gitignore  .gitattributes
├── .clang-format             # BasedOnStyle: Google
├── .clang-tidy               # checks + Google naming
│
├── cmake/
│   ├── CompilerOptions.cmake # mymoney_compile_options INTERFACE target, mymoney_target_defaults()
│   └── Dependencies.cmake    # FetchContent pins: SQLite, GoogleTest, android_openssl
│
├── docs/
│   ├── PROJECT_PLAN.md       # this file
│   └── adr/                  # Architecture Decision Records
│
├── src/
│   ├── core/                 # mymoney_core (static lib) — pure C++23
│   │   ├── CMakeLists.txt
│   │   ├── version.h, version.cpp.in   # generated from project(VERSION)
│   │   ├── money.h / money.cpp
│   │   ├── account.h, category.h, operation.h, exchange_rate.h …
│   │   ├── repositories/     # interfaces: account_repository.h, operation_repository.h …
│   │   └── services/         # operation_service, balance_service, report_service …
│   │
│   ├── storage/              # mymoney_storage (static lib) — pure C++23 + SQLite (from M2)
│   │   ├── CMakeLists.txt
│   │   ├── sqlite/           # own wrapper: database.h, statement.h, transaction.h
│   │   ├── migrations/       # 0001_initial.sql, …
│   │   └── sqlite_account_repository.h / .cpp …
│   │
│   ├── importer/             # mymoney_importer (static lib) — pure C++23: the old app's backup (M8)
│   │
│   ├── cli/                  # mymoney_cli (executable "mymoney-cli") — pure C++23
│   │   ├── CMakeLists.txt
│   │   ├── main.cpp          # composition root
│   │   └── commands/         # account, operation, report, balance, import …
│   │
│   ├── ui/                   # mymoney_ui (static lib) — Qt, QML module "MyMoney.UI"
│   │   ├── CMakeLists.txt
│   │   ├── .clang-tidy       # inherits the root config, relaxes rules that conflict with Qt
│   │   ├── models/           # account_list_model.h/.cpp …
│   │   ├── controllers/      # operation_editor.h/.cpp …
│   │   └── qml/
│   │       ├── Main.qml
│   │       ├── pages/        # AccountsPage.qml, JournalPage.qml …
│   │       └── components/   # MoneyField.qml, CategoryPicker.qml …
│   │
│   └── app/                  # mymoney_app (executable "MyMoney") — Qt
│       ├── CMakeLists.txt    # also the Android package settings
│       └── main.cpp          # composition root
│
├── android/                  # later: AndroidManifest.xml, res/ (icons) — not needed in M0
│
└── tests/                    # one test executable per layer
    ├── CMakeLists.txt
    ├── core/                 # mymoney_core_tests: version_test.cpp, money_test.cpp …
    ├── storage/              # mymoney_storage_tests: SQLite ":memory:"
    ├── importer/             # mymoney_importer_tests: synthetic backup XML
    ├── cli/                  # mymoney_cli_tests
    └── ui/                   # mymoney_ui_tests: Qt models and editors (needs Qt)
```

Notes:

- File names: `snake_case.h` / `snake_case.cpp` (ADR-0011 — `.cpp` instead of Google's `.cc`).
  QML files keep the QML convention (`PascalCase.qml`), because the file name is the QML type name.
- Includes are written from `src/`: `#include "core/version.h"` (Google style: path from the
  project's source root). Header guards follow the same path: `MYMONEY_CORE_VERSION_H_`.
- **The Qt part is optional in the build:** `MYMONEY_BUILD_UI=OFF` builds only the pure C++
  targets — no Qt needed.
- Build directories: `build/<preset>/` inside the repo (git-ignored), or Qt Creator's own.

---

## 8. Build configurations

| Configuration | Toolchain | Builds | Used for |
|---|---|---|---|
| Desktop Debug | MSVC x64 | everything | daily work, tests, debugging |
| Desktop Debug, no UI | MSVC x64 | core, storage, cli, tests | fast loop for non-UI work |
| Desktop Release | MSVC x64 | everything | CLI for daily use on PC |
| Android x86_64 Debug | Qt Android x86_64 | core, storage, ui, app | emulator |
| Android arm64 Debug | Qt Android arm64-v8a | core, storage, ui, app | phone testing |
| Android arm64 Release (signed) | Qt Android arm64-v8a | core, storage, ui, app | daily use (M9) |
| Linux Debug | GCC 15 in WSL | everything | portability (M10) |

---

## 9. Quality and workflow

- **Git:** small commits; one branch per milestone (`m2-storage`), merged into `master` when
  "done when" is met.
- **Tests:** every business rule in `core` and every repository in `storage` has tests.
- **Review:** you review every diff before merge; bigger milestones also get a `/code-review`.
- **Style:** clang-format on save; clang-tidy clean (ADR-0008).
- **Warnings:** `/W4 /permissive-` (MSVC); `-Wall -Wextra -Wpedantic -Wshadow -Wconversion
  -Wsign-conversion -Wold-style-cast -Wnon-virtual-dtor` (clang/GCC); warnings are errors in
  all our own targets, never in third-party code (ADR-0011).
- **Sanitizers:** AddressSanitizer + UBSan runs in WSL from time to time.
- **CI (M10):** GitHub Actions — Windows + Linux build and tests, Android APK build.

---

## 10. Milestones (roadmap)

Each milestone is small enough for a few evenings. "Learn" lists the topics we discuss.

### M0 — Skeleton runs everywhere — ✅ done 2026-10-16
- **Build:** CMake structure, presets, compiler options, `.gitattributes`, `.gitignore`,
  `.clang-format`, `.clang-tidy`; `core` with the generated version; `mymoney-cli --version`;
  GoogleTest with a first test; a QML window showing the version on desktop, emulator and phone;
  Android package ID, name and version set in CMake. No `storage` yet (M2).
- **Learn:** CMake targets and presets, `FetchContent`, generated files (`configure_file`),
  `qt_add_executable`, `qt_add_qml_module` (static modules + plugins), how an APK is built,
  kits vs presets, clang-format/clang-tidy.
- **Done when:** the same commit builds and runs on all targets; tests run in Qt Creator.
- **Decisions:** D17 ✔, D18 ✔, D20 ✔, M0 build decisions ✔ ([ADR-0011](adr/0011-build-system-and-skeleton.md)).

### M1 — Domain core — ✅ done 2026-10-18
- **Build:** `Money`, `CurrencyCode`, `Account`, `Category` (depth rule), `Operation` +
  `Movement` (shape rules), repository interfaces, `OperationService` with in-memory fakes.
- **Learn:** value types, `operator<=>`, `constexpr`, strong types, overflow-safe arithmetic,
  `std::expected`, interfaces and dependency injection without a framework, GoogleTest/GoogleMock.
- **Done when:** all business rules from ADR-0006 are covered by tests.
- **Decisions:** D2 ✔, D3 ✔, D4 ✔, D5 ✔, D16 ✔, D23 ✔ — design in [ADR-0012](adr/0012-domain-model.md).

### M2 — Storage — ✅ done 2026-10-18
- **Build:** SQLite wrapper; migrations; repositories for currencies, accounts, categories,
  operations + movements; posting in one transaction.
- **Learn:** SQLite C API, RAII for C handles, variadic templates for binding, SQL basics
  (`CREATE TABLE`, `JOIN`, `GROUP BY`, `WITH RECURSIVE`), transactions, `PRAGMA user_version`.
- **Done when:** tests post operations into `:memory:` and read correct balances; migrations
  on an existing DB are a no-op.
- **Decisions:** D6 ✔, D7 ✔ — design in [ADR-0013](adr/0013-storage-design.md).

### M3 — CLI — ✅ done 2026-10-18
- **Build:** `mymoney_cli` commands: accounts, categories, add operation, journal, balances,
  income/expense report.
- **Learn:** command-line design, argument parsing (D22), text tables, exit codes, composition root.
- **Done when:** you can run a test month of your finances through the CLI only.
- **Decisions:** D22 ✔ — design in [ADR-0014](adr/0014-cli-design.md).

### M3b — Category groups — ✅ done 2026-10-19
- **Decided 2026-10-18 (option B, "folders and files"):** a category *group* only contains
  categories and never has operations; a *category* has operations and never has children.
  Groups exist only at the root (max depth 2); a category is at the root or inside a group of
  the same kind; names are unique across groups and categories.
- **Build:** `Category::is_group`; service rules; migration `0003` (column, conversion of
  M3 data, triggers); fakes mirror the triggers; CLI `group add <name> --kind K`,
  `category add <name> [--group NAME] [--kind K]` (replaces `--parent`), groups marked in
  `category list`.
- **Learn:** SQLite triggers and `RAISE`, `ALTER TABLE ADD COLUMN`, data migrations.
- **Done when:** the M3 test database migrates without losing an operation; operations on
  groups are refused by the service and by the database.
- **Decisions:** D25 ✔ — design in [ADR-0015](adr/0015-category-groups.md).

### M4 — First UI: accounts and balances — ✅ done 2026-10-21
- **Build:** Qt Quick app (Material, bottom tabs + `StackView`) with the accounts page
  (balances, totals per currency, archived hidden), account form (add, rename, archive),
  currency form; `AccountService::Rename/Unarchive`; wiring shared as
  `storage::AppServices`; `mymoney_ui_tests` for models and editors.
- **Learn:** `QAbstractListModel` and roles, `QML_ELEMENT` / `QML_SINGLETON`, `ListView`,
  Qt Quick Controls, `StackView`, bindings, C++ ↔ QML type conversions, `QLocale`, qmllint.
- **Done when:** you can create accounts on the phone; data survives app restart.
- **Decisions:** D10 ✔, D11 ✔, D12 ✔, D19 ✔ — design in [ADR-0016](adr/0016-first-ui-accounts.md).

### M5 — Entering operations (UI) — ✅ done 2026-10-25
- **Build:** one operation form (Expense / Income / Transfer switch) opened by `+` on the
  Accounts page; amount with the number keyboard; recent-category chips and a grouped
  category picker; account picker; Today / Yesterday / calendar; pre-filled values from the
  data (`OperationRepository::Latest`, `RecentCategories`); "saved" message on return.
- **Learn:** form controllers, `Q_PROPERTY` + `NOTIFY`, validation, Android keyboard behaviour,
  `ListView` sections, `MonthGrid`, dates across the C++ / QML border.
- **Done when:** adding an expense on the phone takes < 10 seconds.
- **Decisions:** D26 ✔ — design in [ADR-0017](adr/0017-entering-operations-ui.md).

### M5b — Category screens — ✅ done 2026-10-25
- **Why:** categories are MVP (section 3.1), but no milestone had screens for them; on the
  phone (its own database) there were none, so only transfers could be entered.
- **Build:** Categories page (`⋮` → Categories) with the tree of groups and categories per
  kind; add a group, add a category (root or group), rename both; "+ New category" in the
  category picker of the operation form; `CategoryService::Rename`.
- **Learn:** tree-like lists in a flat `ListView`, reusing a form from two places, model
  updates after an edit.
- **Done when:** a fresh phone can be set up in the app alone: currency, accounts, categories.
- **Decisions:** D27 ✔ — design in [ADR-0018](adr/0018-category-screens.md).

### M6 — Journal (UI) — ✅ done 2026-10-25
- **Build:** Journal as the second bottom tab; one month at a time (newest first, day
  headers); filters for account, category or group, and comment text (SQL `LIKE` over the
  whole history, at most 200 results); editing in the operation form and deleting with a
  confirmation; `OperationRepository::Replace/Delete`, `OperationService::Update/Delete`;
  operations on archived accounts are frozen. Found on the phone: swiping between tabs,
  Android back navigation, the tab bar above the navigation bar (ADR-0016 amendment), and an
  adb smoke test of the back navigation on two emulators (`tools/android-back-test.ps1`,
  ADR-0019 amendment).
- **Learn:** filtering in SQL vs proxy models; model updates after edits; date sections;
  replacing rows in one transaction; Android back and edge-to-edge in Qt; UI tests with adb.
- **Done when:** a month of test data is easy to browse on the phone.
- **Decisions:** D28 ✔ — design in [ADR-0019](adr/0019-journal.md).

M7 was split on 2026-10-27 into M7a–M7f: the old app has features the import (M8) needs
first — rates in transfers, a balance check, refunds, debts, joint expenses and labels. The
report comes last, so it counts refunds and joint expenses correctly and can filter by label.

### M7a — Exchange rates and balances in a chosen currency — ✅ done 2026-12-07
- **Build:** exchange rates from the ECB (default) and the CBR (RUB, KZT), manual rates
  (USDT), with a rate source per currency (Auto, ECB, CBR, Manual, Off); exact conversion
  along chains of rates through EUR (multiply-then-divide with 128-bit intermediates); the
  feeds' rules (which feed is due, what is stored, status texts) in `RateUpdateService` in
  core, Qt Network only as transport; settings in the database; currency codes of 3–5
  letters; `rate` CLI commands (file import, manual rates, `balance --in`). In the app: the
  Accounts total in a display currency (balances without a rate are named, not counted as
  0), a Currencies page (latest rate, its source and date, old rates marked after 7 days,
  Update button) and a page per currency (rate source, manual rate, recent rates); rates are
  downloaded once a day on start. HTTPS on Android with KDAB's prebuilt OpenSSL
  (`android_openssl`, pinned in `cmake/Dependencies.cmake`).
- **Learn:** exact decimal arithmetic (128-bit intermediates), keeping an external
  service's rules in pure C++ with Qt Network only as transport, TLS on Android, parsing a
  provider's format.
- **Done when:** the Accounts page shows a correct total in any of your currencies. ✔ On
  the emulator: ECB and CBR downloaded over HTTPS, the total in a chosen currency, a manual
  USDT rate. The back test does not open the new pages yet; they were checked by hand.
- **Decisions:** D21 ✔ — design in [ADR-0020](adr/0020-exchange-rates.md).

### M7b — Operation form: exchange rate and balance check — ✅ done 2026-12-08
- **Build:** cross-currency transfers show the rate; amount out, amount in and rate are
  linked (the two last edited are kept, the third is calculated), pre-filled with the
  market rate; the rate reads in its ≥ 1 direction, with a flip button; the stored truth
  stays the two amounts. Accounts get a setting "may go below zero" (credit cards, loans);
  for the others a warning, with confirmation, when a change would take the account below
  zero on any day from its date on. CLI: `transfer --rate`, warnings after saving,
  `account set --below-zero`.
- **Learn:** linked form fields without update loops, decimal input, running balances in SQL
  (window functions).
- **Done when:** a cross-currency transfer is entered from an amount and a rate in either
  direction, and gives the same amounts as the old app. ✔ Tested in core (every edit order,
  both directions, half-away-from-zero rounding as in the old app; not compared with the old
  app's own output) and on the emulator: 50 EUR at the ECB market rate 1.0865 gives
  54.33 USD, and 500 EUR from *Card* (100 EUR) asks "Save anyway?". The back test checks the
  question on both emulators (on emulators only: it taps Save).
- **Decisions:** D29 ✔ — design in [ADR-0021](adr/0021-transfer-rate-and-balance-check.md).

### M7c — Refunds — ✅ done 2026-12-08
- **Build:** a new operation type `refund`: one positive movement on one of your accounts
  with an **expense** category, so it reduces that expense. Optionally linked to the
  original expense (`refund_of`): same currency, the original's category (it follows the
  expense when that changes), dated on or after it; an expense with refunds cannot be
  deleted. Entered with a *Refund* button in a stored expense's form (account, category and
  the amount not yet refunded pre-filled), or without a link on a fourth *Refund* tab; the
  journal shows "refunded 90 of 100", with a warning when the refunds exceed the original.
  CLI: `refund`, operation ids in the journal. In the report a refund counts on its own date
  (cash basis). Migration 0006 rebuilds the `operation` table.
- **Learn:** amending the ledger's shape rules (ADR-0006), links between operations,
  rebuilding an SQLite table in a migration.
- **Done when:** a returned ticket gives the correct balance on every day and the correct
  expense per category (the journal's category filter; the report itself is M7f).
  ✔ On the emulator: an 80.00 EUR *Train ticket* (2 Dec) on *Card* (100.00 on 1 Dec), refunded
  with the Refund button (pre-filled 80.00, changed to 50.00, then 40.00 more after "Save
  anyway?"): *Card* is 100.00 / 20.00 / 20.00 / 110.00 at the end of 1, 2, 7 and 8 Dec; the
  journal shows "Refunded 90.00 of 80.00" in orange, and its *Travel* filter shows the ticket
  with both refunds. The back test passes on both emulators. The CLI got operation ids
  (`#id`) and `refund [--of ID]`.
- **Decisions:** D30 ✔ — design in [ADR-0022](adr/0022-refunds.md).

### M7d — People, debts and joint expenses — ✅ done 2026-12-09
- **Build:** a People catalogue; a debt account per person and currency, created on demand,
  shown in a People tab apart from your own money; lending, borrowing and repaying as
  transfers; joint expenses — an expense whose payer's account pays the total and whose
  shares go to the people's debt accounts, all with the expense's category (*Split with…*,
  *Split equally*); `person`, `people`, `@Anna` and `--share` in the CLI. A friend paying for
  you is not recorded; paying them back is a plain expense.
- **Learn:** extending the ledger's shape rules (ADR-0006), report sums over movements.
- **Done when:** a joint expense and a repayment give the same balances and debts as the old
  app.
  ✔ On the emulator, all through the app: a 90.00 EUR *Groceries* expense on *Card* (110.00)
  split equally with Anna and Boris (30.00 each, "Your share: 30.00"), then Anna paying back
  30.00 from *Anna · EUR* (the picker's People section) to *Card*: *Card* 20.00, then 50.00;
  the People tab shows Boris "owes you 30.00 EUR", Anna nothing, "Owed to you: 30.00 EUR"; the
  journal note reads "your share 30.00 · Anna 30.00, Boris 30.00", and a tap on Boris shows
  only the dinner. The back test got two People checks and passes on both emulators. Found on
  the way: Android's font has no `✕`/`✎` (empty boxes, also the journal's filter chips since
  M6) — now `×` and "Edit".
- **Decisions:** D31 — design in [ADR-0023](adr/0023-people-debts-joint-expenses.md).

### M7e — Labels — ✅ done 2026-12-10
- **Build:** a label catalogue (add, rename, archive, delete when unused) on a Labels page;
  labels as chips on an operation - picked from suggestions or recent labels, or created by
  typing, nothing pre-filled; a refund gets its expense's labels; filter by one label in
  the journal; `label`, `labels`, `--label` and `journal --label` in the CLI.
- **Learn:** many-to-many tables, chips input in QML.
- **Done when:** the operations of a trip are found by their label.
  ✔ On the emulator, all through the app: a 40.00 EUR *Groceries* expense got a new label
  *Trip* typed in the form (a mistyped chip "Tri", removed before saving, was never created),
  a 15.00 one got it from the recent-label chip; the journal shows *Trip* under both, the
  Labels page "Trip · 2 operations", and a tap on it opens the journal filtered to the two
  expenses (the Salary hidden); the refund of the 40.00 starts with *Trip*. Found on the way:
  Android pans the window once, when the keyboard opens, so suggestions below the label field
  were hidden and rows appearing above it pushed it under the keyboard — the suggestions are
  now above the field, which keeps its place on screen while it has the focus (CLAUDE.md,
  Gotchas). The back test got two Labels checks and passes on both emulators.
- **Decisions:** D32 ✔ — design in [ADR-0024](adr/0024-labels.md).

### M7f — Income/expense report
- **Build:** income and expenses by category tree (groups with their categories, largest
  first), per currency without conversion (ADR-0004), one currency at a time; a month, a
  year or a custom range; account, category and label filters; joint expenses count only
  your share, also with an account filter; refunds on their own date. A *Report* tab; a tap
  on a category opens the journal; `report` in the CLI.
- **Learn:** aggregate SQL, report UI (tree / table), Qt Graphs basics (optional).
- **Done when:** a month's report matches the same month in the old app (checked again with
  the full history after M8).
  ✔ Built and checked on the emulator against the CLI's `report` on the same database (two
  months, a group with two categories, a refund, a dollar expense, a label): December, the
  dollars alone (net in red), the year 2026 and the range 3 Nov – 31 Dec 2026 show the
  CLI's sums; a tap on *Restaurants* opens the journal at December filtered by it, and in
  range mode the rows are not tappable. The back test got two Report checks and passes on
  both emulators. Still open: the comparison with a month in the old app.
- **Decisions:** D33 ✔ — design in [ADR-0025](adr/0025-income-expense-report.md).

### M8 — Import from the old app — ✅ done 2026-12-25
- **Build:** `mymoney-cli import <backup.xml>` reads the old app's own backup file (no
  exporter in 1C) into an empty database, all or nothing - or, after a yes (or
  `--replace`), replaces a database that has data, keeping a copy of it; a small hand-written XML reader;
  a new pure C++ library `src/importer`. Every document is mapped by the old app's posting
  rules: level-3 categories merged into their parents, people, debts, joint expenses,
  refunds and labels; debt write-offs and opening balances in categories of their own; no
  exchange rates (the backup has none). A debt account may pay an expense or receive an
  income (ADR-0023 amendment). The importer replays the old registers and compares every
  account's balance and the report month by month; skipped and changed documents go to an
  import report; progress in percent.
- **Learn:** XML parsing, mapping one data model onto another, nested transactions,
  validating an import against an independent computation.
- **Done when:** the full history since 2012 is in MyMoney, the replayed registers match
  every month, and today's balances match the old app.
  ✔ Built (2026-12-21): the real backup imports in 19 s (Debug) into a new
  database, and the replayed registers match every account at every month end and the
  report every month. Documents that change nothing are skipped, the rest
  become operations.
  ✔ A fresh backup imported on 2026-12-25: every account's balance equals the old app's.
  Debts are one balance per person and currency; the old app also splits them by label
  (ADR-0026, amendment 2026-12-25).
- **Decisions:** D15 ✔ — design in [ADR-0026](adr/0026-import-from-the-old-app.md).

### M9 — Ready for daily use on Android
- **Build:** backup/restore of the DB file, app icon, signed release APK on the phone.
- **Learn:** Android storage model, file sharing on Android, signing, release vs debug.
- **Done when:** you use MyMoney instead of the old app for one week without problems.
- **Decisions:** D13.

### M10 — Linux and CI
- **Build:** Linux build in WSL (GCC 15); GitHub Actions for Windows/Linux + Android APK.
- **Learn:** portability, CI pipelines, artifacts.
- **Done when:** every push is built and tested automatically.

### Later
Balance history, charts, recurring operations, PIN lock, sync (D14), translations (D19), a
settings page (first setting: turning off the rate download on app start — ADR-0020).

---

## 11. Decisions

*Status:* ☐ open · ◐ in discussion / partly decided · ☑ decided (with ADR)

| ID | Question | Before | Status |
|---|---|---|---|
| D1 | MVP scope | M0 | ☑ section 3 (2026-10-13) |
| D2 | Ledger model | M1 | ☑ B, operations + movements — [ADR-0006](adr/0006-ledger-model-operations-and-movements.md) |
| D3 | Multi-currency | M1 | ☑ yes — [ADR-0004](adr/0004-multi-currency-from-start.md), amended by D21 |
| D4 | ID type | M1 | ☑ int64 from storage, strong ID types — [ADR-0012](adr/0012-domain-model.md) |
| D5 | Qt in `core`? | M1 | ☑ no, pure C++23 — [ADR-0002](adr/0002-core-is-pure-cpp23.md) |
| D6 | Storage technology and access | M2 | ☑ SQLite + own C++ wrapper — [ADR-0007](adr/0007-sqlite-with-own-cpp-wrapper.md) |
| D7 | Migrations and date storage | M2 | ☑ embedded `.sql` files + `user_version`; ISO TEXT dates — [ADR-0013](adr/0013-storage-design.md) |
| D8 | Test framework | M1 | ☑ GoogleTest — [ADR-0003](adr/0003-googletest.md) |
| D9 | C++ standard | M0 | ☑ C++23; GCC 15 on Linux — [ADR-0002](adr/0002-core-is-pure-cpp23.md) |
| D10 | Visual style | M4 | ☑ Material, light/dark from the system — [ADR-0016](adr/0016-first-ui-accounts.md) |
| D11 | Navigation and desktop layout | M4 | ☑ bottom tabs + `StackView` per tab — [ADR-0016](adr/0016-first-ui-accounts.md) |
| D12 | How QML gets C++ objects | M4 | ☑ B, singletons created in `main` — [ADR-0016](adr/0016-first-ui-accounts.md) |
| D13 | Backup strategy | M9 | ☐ |
| D14 | Sync between devices | later | ☐ |
| D15 | Import from the old app | M8 | ☑ the old app's backup XML into an empty database (or one replaced after a yes, a copy kept: amendment 2026-12-21), one transaction; mapping by its posting rules; debt write-offs and opening balances in their own categories; the old registers replayed as the check — [ADR-0026](adr/0026-import-from-the-old-app.md) |
| D16 | Error handling | M1 | ☑ no exceptions, `std::expected` — [ADR-0008](adr/0008-google-cpp-style.md) |
| D17 | Code style | M0 | ☑ Google C++ Style — [ADR-0008](adr/0008-google-cpp-style.md) |
| D18 | Name, package ID, repo | M0 | ☑ [ADR-0005](adr/0005-android-package-id.md) |
| D19 | UI language(s) | M4 | ◐ English now (`qsTr()`), Russian translation later — [ADR-0016](adr/0016-first-ui-accounts.md) |
| D20 | How to record decisions | M0 | ☑ ADRs — [ADR-0001](adr/0001-record-decisions-as-adrs.md) |
| D21 | Exchange rates and conversion | M7a | ☑ rate source per currency, *Auto* = ECB first, then CBR; manual USDT; exact chains through EUR; settings in SQLite; Qt Network only as transport — [ADR-0020](adr/0020-exchange-rates.md) (supersedes ADR-0009) |
| D22 | CLI argument parsing | M3 | ☑ hand-written parser + command table — [ADR-0014](adr/0014-cli-design.md) |
| D23 | Logging in pure C++ layers | M1 | ☑ none; frontends log — [ADR-0012](adr/0012-domain-model.md) |
| D24 | Build system and M0 skeleton | M0 | ☑ [ADR-0011](adr/0011-build-system-and-skeleton.md) |
| D25 | Category groups | M3b | ☑ groups hold categories, categories hold operations — [ADR-0015](adr/0015-category-groups.md) |
| D26 | Entering operations in the UI | M5 | ☑ one form, defaults from the data, recent categories — [ADR-0017](adr/0017-entering-operations-ui.md) |
| D27 | Category screens | M5b | ☑ list, add, rename; also from the operation form — [ADR-0018](adr/0018-category-screens.md) |
| D28 | Journal: browsing, editing, deleting | M6 | ☑ month pages, SQL filters incl. comment `LIKE`, archived frozen — [ADR-0019](adr/0019-journal.md) |
| D29 | Rate in transfers, balance check | M7b | ☑ two last edited of amount out / in / rate kept, market rate pre-filled, rate ≥ 1 with flip; accounts may be allowed below zero, others warn and confirm — [ADR-0021](adr/0021-transfer-rate-and-balance-check.md) |
| D30 | Refunds | M7c | ☑ refund type, optionally linked to an expense (same currency, its category), counted on its own date; an expense with refunds is not deleted — [ADR-0022](adr/0022-refunds.md) |
| D31 | People, debts, joint expenses | M7d | ☑ debt accounts per person and currency; a joint expense is an expense with shares on debt accounts, in the one movement table; own money only in the Accounts total — [ADR-0023](adr/0023-people-debts-joint-expenses.md) |
| D32 | Labels | M7e | ☑ label catalogue, many-to-many with operations; recent labels as chips, nothing pre-filled; archive, delete only unused; filter by one label — [ADR-0024](adr/0024-labels.md) |
| D33 | Income/expense report | M7f | ☑ a Report tab; per currency, one at a time; month, year or range; filters on operations (your share also with an account filter); one SQL `GROUP BY` — [ADR-0025](adr/0025-income-expense-report.md) |

### Open decisions

Only what is still open. Decided items are in the table above, with the reasons in their ADRs.

**D13 — Backup (before M9).** Manual export of the DB file via the Android share sheet, and
import back. Android deletes app data on uninstall, so this must exist before daily use.
Wished for (2026-12-21): a backup/restore page with a progress indicator and percentage, as
in the old app; comparing two backups, or the current data with a backup (what was added,
removed or changed, and the balance differences).

**D14 — Sync between devices (later).** Copy the DB file manually; export/import of changes;
a small server. The ids are INTEGER (D4, ADR-0012); merging data from two devices would need
an extra `uuid` column.

**D19 — UI language (later).** The UI is English with every string in `qsTr()` (ADR-0016).
Open: when to add the Russian translation (Qt Linguist), and how the core's English error
messages get translated texts.

---

## 12. Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Data loss on the phone (uninstall, phone lost) | **high** | backup before daily use (M9); keep the old app until MyMoney is proven |
| Import mismatches (14 years of edge cases) | wrong balances | compare balances per account and date with the old app (M8) |
| Exchange-rate precision and missing rates | wrong converted totals | exact arithmetic, clear "latest rate on or before" rule, tests (M7a) |
| Tooling breaks after updates (already happened once) | lost evenings | pin versions in README; update deliberately |
| Qt 6.12.0 is a fresh `.0` release | small bugs | update to 6.12.x patch releases (6.12.1 since 2026-11-30) |
| Scope creep | never reach daily use | strict MVP (section 3.1) |
| Code is written faster than it is understood | nothing is learned | design discussion before code, walkthrough after (section 0) |

---

## 13. Glossary

| Term | Meaning |
|---|---|
| **ABI** | CPU architecture of a binary: `arm64-v8a` (phone), `x86_64` (emulator, PC) |
| **ADR** | Architecture Decision Record — `docs/adr/` |
| **Amalgamation** | SQLite distributed as one C source file, `sqlite3.c` |
| **AVD** | Android Virtual Device — an emulator configuration |
| **Composition root** | the one place (`main`) where all objects are created and connected |
| **Kit** | Qt Creator: Qt version + compiler + debugger + device |
| **Minor units** | the smallest unit of a currency: cents |
| **Migration** | a script that changes the DB schema from version N to N+1 |
| **Movement** | one signed change of one account's balance, created by an operation |
| **Operation** | what the user enters: an expense, income, or transfer |
| **Repository** | an interface for loading/saving domain objects, hiding the storage technology |
