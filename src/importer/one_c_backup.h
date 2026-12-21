#ifndef MYMONEY_IMPORTER_ONE_C_BACKUP_H_
#define MYMONEY_IMPORTER_ONE_C_BACKUP_H_

// The old app's data as its backup file holds it (ADR-0026): one plain struct
// per 1C object, with the fields that its posting code reads. The file is the
// 1C XDTO serialization of a ValueTable with one object per row. Field
// comments give the 1C names.

#include <chrono>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"

namespace mymoney::importer {

// A reference to a 1C object: its UUID as text. The empty reference
// ("00000000-0000-0000-0000-000000000000") is read as "".
using OneCRef = std::string;

// An amount as 1C stores it: two decimals (the registers' resources are
// numbers with 2 fraction digits), in hundredths, with a sign.
struct OneCAmount {
  std::int64_t hundredths = 0;

  friend auto operator<=>(const OneCAmount&, const OneCAmount&) = default;
};

// The amount in minor units of a currency with `digits` decimals; nullopt
// if it has more decimals than that.
[[nodiscard]] std::optional<std::int64_t> ToMinorUnits(OneCAmount amount,
                                                       int digits);

struct OneCCurrency {  // CatalogObject.Валюты
  OneCRef ref;
  std::string code;  // Code: the ISO numeric code ("643"); "" for USDT
  std::string name;  // Description: "руб", "$", "USDT"
  bool deleted = false;

  friend bool operator==(const OneCCurrency&, const OneCCurrency&) = default;
};

struct OneCWallet {  // CatalogObject.Кошельки
  OneCRef ref;
  std::string name;  // Code
  OneCRef currency;  // Валюта
  bool deleted = false;
  // Which operation types the wallet is offered for: ОперацииРасход,
  // ОперацииДоход, ОперацииПеревод, ОперацииДолги. All off: no longer used.
  bool expenses = false;
  bool incomes = false;
  bool transfers = false;
  bool debts = false;

  friend bool operator==(const OneCWallet&, const OneCWallet&) = default;
};

struct OneCCategory {  // CatalogObject.Статьи
  OneCRef ref;
  OneCRef parent;          // Parent: "" at the top
  std::string name;        // Code
  bool is_folder = false;  // IsFolder
  bool expense = false;    // Расходная
  bool income = false;     // Доходная
  bool deleted = false;

  friend bool operator==(const OneCCategory&, const OneCCategory&) = default;
};

// A person (CatalogObject.ФизЛица) or a label (CatalogObject.Метки).
struct OneCNamedItem {
  OneCRef ref;
  std::string name;  // Code
  bool deleted = false;

  friend bool operator==(const OneCNamedItem&, const OneCNamedItem&) = default;
};

// A document's Date: the day, and the time of day that orders the documents
// of one day.
struct OneCDateTime {
  std::chrono::year_month_day date{};
  std::chrono::seconds time{0};

  friend auto operator<=>(const OneCDateTime&, const OneCDateTime&) = default;
};

struct OneCOpeningBalance {  // DocumentObject.ВводОстатков
  OneCRef ref;
  OneCDateTime date;  // Date
  bool deleted = false;
  bool posted = false;
  OneCRef wallet;       // Кошелек
  OneCAmount amount;    // Сумма
  std::string comment;  // Комментарий

  friend bool operator==(const OneCOpeningBalance&,
                         const OneCOpeningBalance&) = default;
};

enum class OneCOperationType : std::uint8_t {  // ТипОперации
  kExpense,                                    // Расход
  kIncome,                                     // Доход
  kTransfer,                                   // Перевод
  kDebt,                                       // Долги
  kReversal,                                   // Сторно: undoes Основание
};

enum class OneCDebtType : std::uint8_t {  // ТипДолга
  kNone,                                  // "" (not a debt operation)
  kDebit,     // Дебет: you give money; the person owes you more
  kCredit,    // Кредит: you get money; the person owes you less
  kWriteOff,  // Списание: the person owes you less, no money moves
  kAccrual,   // Зачисление: the person owes you more, no money moves
  kOffset,    // Взаимозачет: moves a debt from one label to another
};

struct OneCOperation {  // DocumentObject.Операция
  OneCRef ref;
  OneCDateTime date;  // Date
  bool deleted = false;
  bool posted = false;
  OneCOperationType type = OneCOperationType::kExpense;
  OneCDebtType debt_type = OneCDebtType::kNone;
  OneCRef wallet;              // Кошелек
  OneCRef category;            // Статья
  OneCRef currency;            // Валюта
  OneCAmount amount;           // Сумма
  std::string comment;         // Комментарий
  OneCRef receiver_wallet;     // КошелекПриемник (transfers)
  OneCAmount receiver_amount;  // СуммаПриемник (transfers)
  OneCRef person;              // ФизЛицо
  OneCRef label;               // Метка
  OneCRef sender_label;        // МеткаОтправитель (Взаимозачет)
  bool joint = false;          // ОбщиеЗатраты
  OneCAmount joint_amount;     // СуммаОбщиеЗатраты
  OneCAmount debt_amount;      // СуммаДолг
  OneCRef basis;               // Основание (Сторно)

  friend bool operator==(const OneCOperation&, const OneCOperation&) = default;
};

struct OneCBackup {
  std::vector<OneCCurrency> currencies;
  std::vector<OneCWallet> wallets;
  std::vector<OneCCategory> categories;
  std::vector<OneCNamedItem> people;
  std::vector<OneCNamedItem> labels;
  std::vector<OneCOpeningBalance> opening_balances;
  std::vector<OneCOperation> operations;

  friend bool operator==(const OneCBackup&, const OneCBackup&) = default;
};

// Reads the old app's backup file (ADR-0026). Constants and SMS templates
// are skipped; fields the posting code does not read are ignored. Any other
// object type, a missing field, an unknown operation or debt type, an amount
// with more than two decimals or a malformed value is kInvalidArgument naming
// the object - a newer backup that does not fit is refused rather than read
// wrongly.
[[nodiscard]] core::Result<OneCBackup> ReadOneCBackup(std::string_view xml);

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_ONE_C_BACKUP_H_
