#ifndef MYMONEY_TESTS_IMPORTER_BACKUP_FIXTURE_H_
#define MYMONEY_TESTS_IMPORTER_BACKUP_FIXTURE_H_

// Synthetic backups in the old app's format (ADR-0026): never real data.
// Shared by the importer's and the CLI's tests.

#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mymoney::importer::test {

inline constexpr std::string_view kNoRef =
    "00000000-0000-0000-0000-000000000000";
inline constexpr std::string_view kRub = "10000000-0000-0000-0000-000000000643";
inline constexpr std::string_view kCard =
    "20000000-0000-0000-0000-000000000001";
inline constexpr std::string_view kFood =
    "30000000-0000-0000-0000-000000000001";
inline constexpr std::string_view kAnna =
    "40000000-0000-0000-0000-000000000001";
inline constexpr std::string_view kTrip =
    "50000000-0000-0000-0000-000000000001";
inline constexpr std::string_view kExpense =
    "60000000-0000-0000-0000-000000000001";

using Field = std::pair<std::string_view, std::string_view>;

// One row: <Value xsi:type="d3p1:TYPE"> with the fields as written by 1C;
// an empty value is written <d3p1:Name/>, a field with the value "-" is left
// out.
inline std::string Row(std::string_view type,
                       const std::vector<Field>& fields) {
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

inline std::string Backup(std::string_view rows) {
  return "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
         "<ValueTable xmlns=\"http://v8.1c.ru/8.1/data/core\" "
         "xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" "
         "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
         "<column><Name xsi:type=\"xs:string\">Объект</Name><ValueType/>"
         "</column>" +
         std::string(rows) + "</ValueTable>";
}

// An Операция with every field; `changes` replace some of them.
inline std::string Operation(std::initializer_list<Field> changes) {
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

inline std::string Catalogues() {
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

// A backup that imports cleanly: the catalogues above, an opening balance of
// 9 100 RUB on the card and an expense of 1 234.50 RUB from it.
inline std::string SimpleBackup() {
  return Backup(Catalogues() +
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
                Operation({
                    {"ОбщиеЗатраты", "false"},
                    {"СуммаОбщиеЗатраты", "0"},
                    {"СуммаДолг", "0"},
                }));
}

}  // namespace mymoney::importer::test

#endif  // MYMONEY_TESTS_IMPORTER_BACKUP_FIXTURE_H_
