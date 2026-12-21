#include "importer/one_c_backup.h"

#include <chrono>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/error.h"
#include "core/test_util.h"

// Synthetic backups in the old app's format (ADR-0026): never real data.

namespace mymoney::importer {
namespace {

using core::test::Date;

constexpr std::string_view kNoRef = "00000000-0000-0000-0000-000000000000";
constexpr std::string_view kRub = "10000000-0000-0000-0000-000000000643";
constexpr std::string_view kCard = "20000000-0000-0000-0000-000000000001";
constexpr std::string_view kFood = "30000000-0000-0000-0000-000000000001";
constexpr std::string_view kAnna = "40000000-0000-0000-0000-000000000001";
constexpr std::string_view kTrip = "50000000-0000-0000-0000-000000000001";
constexpr std::string_view kExpense = "60000000-0000-0000-0000-000000000001";

using Field = std::pair<std::string_view, std::string_view>;

// One row: <Value xsi:type="d3p1:TYPE"> with the fields as written by 1C;
// an empty value is written <d3p1:Name/>, a field with the value "-" is left
// out.
std::string Row(std::string_view type, const std::vector<Field>& fields) {
  std::string row = std::string(
                        "<row><Value xmlns:d3p1=\"http://v8.1c.ru/8.1/"
                        "data/enterprise/current-config\" "
                        "xsi:type=\"d3p1:") +
                    std::string(type) + "\">";
  for (const auto& [name, value] : fields) {
    if (value == "-") {
      continue;
    }
    const std::string tag = "d3p1:" + std::string(name);
    if (value.empty()) {
      row += std::format("<{}/>", tag);
    } else {
      row += std::format("<{0}>{1}</{0}>", tag, value);
    }
  }
  return row + "</Value></row>";
}

std::string Backup(std::string_view rows) {
  return "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
         "<ValueTable xmlns=\"http://v8.1c.ru/8.1/data/core\" "
         "xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" "
         "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
         "<column><Name xsi:type=\"xs:string\">Объект</Name><ValueType/>"
         "</column>" +
         std::string(rows) + "</ValueTable>";
}

// An Операция with every field; `changes` replace some of them.
std::string Operation(std::initializer_list<Field> changes) {
  std::vector<Field> fields = {
      {"Ref", kExpense},
      {"DeletionMark", "false"},
      {"Date", "2020-03-10T14:05:09"},
      {"Posted", "true"},
      {"ТипОперации", "Расход"},
      {"Кошелек", kCard},
      {"Статья", kFood},
      {"Сумма", "1234.5"},
      {"Комментарий", "Обед &amp; кофе"},
      {"КошелекПриемник", kNoRef},
      {"Курс", "0"},
      {"СуммаПриемник", "0"},
      {"ФизЛицо", kAnna},
      {"ТипДолга", ""},
      {"Метка", kTrip},
      {"КурсПрямой", "false"},
      {"ОбщиеЗатраты", "true"},
      {"СуммаОбщиеЗатраты", "2469"},
      {"СуммаДолг", "-0.05"},
      {"Основание", kNoRef},
      {"Валюта", kRub},
      {"НеУчитыватьРасхождениеДолговЗатрат", "false"},
      {"МеткаОтправитель", kNoRef},
  };
  for (const Field& change : changes) {
    for (Field& field : fields) {
      if (field.first == change.first) {
        field.second = change.second;
      }
    }
  }
  return Row("DocumentObject.Операция", fields);
}

std::string Catalogues() {
  return Row("ConstantValueManager.ВалютаУчета", {{"Value", kRub}}) +
         Row("CatalogObject.Валюты",
             {
                 {"Ref", kRub},
                 {"DeletionMark", "false"},
                 {"Code", "643"},
                 {"Description", "руб"},
                 {"КраткоеНаименование", "руб"},
             }) +
         Row("CatalogObject.Валюты",
             {
                 {"Ref", "10000000-0000-0000-0000-000000000000"},
                 {"DeletionMark", "true"},
                 {"Code", ""},
                 {"Description", "USDT"},
                 {"КраткоеНаименование", "USDT"},
             }) +
         Row("CatalogObject.Кошельки",
             {
                 {"Ref", kCard},
                 {"DeletionMark", "false"},
                 {"Code", "Карта"},
                 {"Валюта", kRub},
                 {"МинимальныйОстаток", "30000"},
                 {"ОперацииРасход", "true"},
                 {"ОперацииДоход", "false"},
                 {"ОперацииПеревод", "true"},
                 {"ОперацииДолги", "false"},
             }) +
         Row("CatalogObject.Статьи",
             {
                 {"IsFolder", "false"},
                 {"Ref", kFood},
                 {"DeletionMark", "false"},
                 {"Parent", kNoRef},
                 {"Code", "Еда"},
                 {"Расходная", "true"},
                 {"Доходная", "false"},
             }) +
         Row("CatalogObject.ФизЛица",
             {{"Ref", kAnna}, {"DeletionMark", "false"}, {"Code", "Анна"}}) +
         Row("CatalogObject.Метки",
             {{"Ref", kTrip}, {"DeletionMark", "false"}, {"Code", "Отпуск"}}) +
         Row("CatalogObject.ШаблоныЧтенияСМС",
             {
                 {"Ref", "70000000-0000-0000-0000-000000000001"},
                 {"ШаблонСумма", "%Покупка%"},
             });
}

TEST(OneCBackupTest, ReadsCataloguesAndDocuments) {
  const core::Result<OneCBackup> backup = ReadOneCBackup(
      Backup(Catalogues() +
             Row("DocumentObject.ВводОстатков",
                 {
                     {"Ref", "80000000-0000-0000-0000-000000000001"},
                     {"DeletionMark", "false"},
                     {"Date", "2015-01-31T23:59:59"},
                     {"Number", "000000001"},
                     {"Posted", "true"},
                     {"Кошелек", kCard},
                     {"Сумма", "10000"},
                     {"Комментарий", ""},
                 }) +
             Operation({})));
  ASSERT_TRUE(backup) << backup.error().message;

  EXPECT_EQ(backup->currencies,
            (std::vector<OneCCurrency>{
                {.ref = std::string(kRub), .code = "643", .name = "руб"},
                {.ref = "10000000-0000-0000-0000-000000000000",
                 .code = "",
                 .name = "USDT",
                 .deleted = true},
            }));
  EXPECT_EQ(backup->wallets, (std::vector<OneCWallet>{{
                                 .ref = std::string(kCard),
                                 .name = "Карта",
                                 .currency = std::string(kRub),
                                 .expenses = true,
                                 .transfers = true,
                             }}));
  EXPECT_EQ(backup->categories, (std::vector<OneCCategory>{{
                                    .ref = std::string(kFood),
                                    .parent = "",
                                    .name = "Еда",
                                    .expense = true,
                                }}));
  EXPECT_EQ(backup->people, (std::vector<OneCNamedItem>{
                                {.ref = std::string(kAnna), .name = "Анна"}}));
  EXPECT_EQ(backup->labels,
            (std::vector<OneCNamedItem>{
                {.ref = std::string(kTrip), .name = "Отпуск"}}));
  EXPECT_EQ(
      backup->opening_balances,
      (std::vector<OneCOpeningBalance>{{
          .ref = "80000000-0000-0000-0000-000000000001",
          .date = {.date = Date(2015, 1, 31),
                   .time = std::chrono::hours(23) + std::chrono::minutes(59) +
                           std::chrono::seconds(59)},
          .posted = true,
          .wallet = std::string(kCard),
          .amount = {.hundredths = 1000000},
          .comment = "",
      }}));
  EXPECT_EQ(
      backup->operations,
      (std::vector<OneCOperation>{{
          .ref = std::string(kExpense),
          .date = {.date = Date(2020, 3, 10),
                   .time = std::chrono::hours(14) + std::chrono::minutes(5) +
                           std::chrono::seconds(9)},
          .posted = true,
          .type = OneCOperationType::kExpense,
          .debt_type = OneCDebtType::kNone,
          .wallet = std::string(kCard),
          .category = std::string(kFood),
          .currency = std::string(kRub),
          .amount = {.hundredths = 123450},
          .comment = "Обед & кофе",
          .receiver_wallet = "",
          .receiver_amount = {},
          .person = std::string(kAnna),
          .label = std::string(kTrip),
          .sender_label = "",
          .joint = true,
          .joint_amount = {.hundredths = 246900},
          .debt_amount = {.hundredths = -5},
          .basis = "",
      }}));
}

TEST(OneCBackupTest, ReadsEveryOperationAndDebtType) {
  const core::Result<OneCBackup> backup = ReadOneCBackup(
      Backup(Operation({{"ТипОперации", "Доход"}}) +
             Operation({
                 {"ТипОперации", "Перевод"},
                 {"КошелекПриемник", kCard},
                 {"СуммаПриемник", "5000"},
             }) +
             Operation({{"ТипОперации", "Сторно"}, {"Основание", kExpense}}) +
             Operation({{"ТипОперации", "Долги"}, {"ТипДолга", "Дебет"}}) +
             Operation({{"ТипОперации", "Долги"}, {"ТипДолга", "Кредит"}}) +
             Operation({{"ТипОперации", "Долги"}, {"ТипДолга", "Списание"}}) +
             Operation({{"ТипОперации", "Долги"}, {"ТипДолга", "Зачисление"}}) +
             Operation({
                 {"ТипОперации", "Долги"},
                 {"ТипДолга", "Взаимозачет"},
                 {"МеткаОтправитель", kTrip},
             })));
  ASSERT_TRUE(backup) << backup.error().message;
  ASSERT_EQ(backup->operations.size(), 8U);
  const auto& ops = backup->operations;
  EXPECT_EQ(ops.at(0).type, OneCOperationType::kIncome);
  EXPECT_EQ(ops.at(1).type, OneCOperationType::kTransfer);
  EXPECT_EQ(ops.at(1).receiver_wallet, kCard);
  EXPECT_EQ(ops.at(1).receiver_amount.hundredths, 500000);
  EXPECT_EQ(ops.at(2).type, OneCOperationType::kReversal);
  EXPECT_EQ(ops.at(2).basis, kExpense);
  EXPECT_EQ(ops.at(3).debt_type, OneCDebtType::kDebit);
  EXPECT_EQ(ops.at(4).debt_type, OneCDebtType::kCredit);
  EXPECT_EQ(ops.at(5).debt_type, OneCDebtType::kWriteOff);
  EXPECT_EQ(ops.at(6).debt_type, OneCDebtType::kAccrual);
  EXPECT_EQ(ops.at(7).type, OneCOperationType::kDebt);
  EXPECT_EQ(ops.at(7).debt_type, OneCDebtType::kOffset);
  EXPECT_EQ(ops.at(7).sender_label, kTrip);
}

TEST(OneCBackupTest, ReadsAmountsExactly) {
  const auto amount = [](std::string_view text) {
    const core::Result<OneCBackup> backup =
        ReadOneCBackup(Backup(Operation({{"Сумма", text}})));
    return backup ? backup->operations.at(0).amount.hundredths : -1;
  };
  EXPECT_EQ(amount("0"), 0);
  EXPECT_EQ(amount("1234.5"), 123450);
  EXPECT_EQ(amount("0.07"), 7);
  EXPECT_EQ(amount("-300"), -30000);
  EXPECT_EQ(amount("999999999999999.99"), 99999999999999999);
}

// A backup that does not fit is refused, not read wrongly.
TEST(OneCBackupTest, RefusesWhatItDoesNotKnow) {
  const std::string op = "DocumentObject.Операция " + std::string(kExpense);
  // The backup and its error.
  const std::vector<std::pair<std::string, std::string>> cases = {
      {
          Backup(Operation({{"Сумма", "1.234"}})),
          "the backup: " + op +
              ": Сумма '1.234' is not an amount with at most two decimals",
      },
      {
          Backup(Operation({{"Сумма", "1."}})),
          "the backup: " + op +
              ": Сумма '1.' is not an amount with at most two decimals",
      },
      {
          Backup(Operation({{"Сумма", "1 000"}})),
          "the backup: " + op +
              ": Сумма '1 000' is not an amount with at most two decimals",
      },
      {
          Backup(Operation({{"ТипОперации", "Обмен"}})),
          "the backup: " + op + ": unknown ТипОперации 'Обмен'",
      },
      {
          Backup(Operation({{"ТипДолга", "Прощение"}})),
          "the backup: " + op + ": unknown ТипДолга 'Прощение'",
      },
      {
          Backup(Operation({{"Основание", "-"}})),
          "the backup: " + op + ": no field Основание",
      },
      {
          Backup(Operation({{"Статья", "Еда"}})),
          "the backup: " + op + ": Статья 'Еда' is not a reference",
      },
      {
          Backup(Operation({{"Posted", "1"}})),
          "the backup: " + op + ": Posted '1' is not true or false",
      },
      {
          Backup(Operation({{"Date", "2017-02-30T00:00:00"}})),
          "the backup: " + op +
              ": Date '2017-02-30T00:00:00' is not a date and time",
      },
      {
          Backup(Operation({{"Date", "2017-02-03"}})),
          "the backup: " + op + ": Date '2017-02-03' is not a date and time",
      },
      {
          Backup(Row("DocumentObject.Перемещение", {})),
          "the backup: unknown object type 'DocumentObject.Перемещение'",
      },
      {
          Backup(Row("CatalogObject.Метки",
                     {{"Ref", kTrip}, {"Code", "a"}, {"Code", "b"}})),
          "the backup: CatalogObject.Метки: field Code appears twice",
      },
      {
          Backup("<row><Value><d3p1:Ref/></Value></row>"),
          "the backup: a Value without xsi:type",
      },
      {Backup("<row/>"), "the backup: a row without a Value"},
      {Backup("<other/>"), "the backup: unexpected <other> in the table"},
      {
          "<Workbook/>",
          "the backup: this is not a backup of the old app: no ValueTable",
      },
      {
          "<ValueTable><row>",
          "XML error at byte 17: the document ends inside <row>",
      },
  };
  for (const auto& [xml, error] : cases) {
    const core::Result<OneCBackup> backup = ReadOneCBackup(xml);
    ASSERT_FALSE(backup) << error;
    EXPECT_EQ(backup.error().code, core::ErrorCode::kInvalidArgument);
    EXPECT_EQ(backup.error().message, error);
  }
}

TEST(OneCBackupTest, AnEmptyTableIsAnEmptyBackup) {
  const core::Result<OneCBackup> backup = ReadOneCBackup(Backup(""));
  ASSERT_TRUE(backup);
  EXPECT_EQ(*backup, OneCBackup{});
}

}  // namespace
}  // namespace mymoney::importer
