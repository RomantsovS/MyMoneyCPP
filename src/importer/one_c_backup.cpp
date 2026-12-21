#include "importer/one_c_backup.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "core/date_text.h"
#include "core/error.h"
#include "importer/xml_reader.h"

namespace mymoney::importer {

std::optional<std::int64_t> ToMinorUnits(OneCAmount amount, int digits) {
  constexpr int kOneCDigits = 2;
  std::int64_t minor = amount.hundredths;
  for (int i = kOneCDigits; i < digits; ++i) {
    minor *= 10;
  }
  for (int i = digits; i < kOneCDigits; ++i) {
    if (minor % 10 != 0) {
      return std::nullopt;
    }
    minor /= 10;
  }
  return minor;
}
namespace {

constexpr std::string_view kEmptyRef = "00000000-0000-0000-0000-000000000000";
// More digits could overflow std::int64_t hundredths.
constexpr std::size_t kMaxAmountDigits = 15;

std::unexpected<core::Error> BackupError(std::string message) {
  return core::MakeError(core::ErrorCode::kInvalidArgument,
                         "the backup: " + std::move(message));
}

// The leaf fields of one object, by local name: "Сумма" -> "3700".
using Fields = std::map<std::string, std::string, std::less<>>;

bool IsHexDigit(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}

// "8-4-4-4-12" hexadecimal digits.
bool IsUuid(std::string_view text) {
  constexpr std::size_t kLength = 36;
  if (text.size() != kLength) {
    return false;
  }
  for (std::size_t i = 0; i < text.size(); ++i) {
    const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? text.at(i) != '-' : !IsHexDigit(text.at(i))) {
      return false;
    }
  }
  return true;
}

std::optional<std::int64_t> ParseDigits(std::string_view digits) {
  std::int64_t value = 0;
  const char* const last = std::to_address(digits.end());
  const auto [end, error] =
      std::from_chars(std::to_address(digits.begin()), last, value);
  if (digits.empty() || error != std::errc() || end != last ||
      !std::ranges::all_of(digits,
                           [](char c) { return c >= '0' && c <= '9'; })) {
    return std::nullopt;
  }
  return value;
}

// "-1234.5" -> -123450 hundredths.
std::optional<OneCAmount> ParseOneCAmount(std::string_view text) {
  const bool negative = text.starts_with('-');
  if (negative) {
    text.remove_prefix(1);
  }
  const std::size_t point = text.find('.');
  const std::string_view whole = text.substr(0, point);
  const std::string_view fraction = point == std::string_view::npos
                                        ? std::string_view()
                                        : text.substr(point + 1);
  if (whole.size() > kMaxAmountDigits || fraction.size() > 2 ||
      (point != std::string_view::npos && fraction.empty())) {
    return std::nullopt;
  }
  const std::optional<std::int64_t> units = ParseDigits(whole);
  std::optional<std::int64_t> cents = std::int64_t{0};
  if (!fraction.empty()) {
    cents = ParseDigits(fraction);
    if (cents.has_value() && fraction.size() == 1) {
      *cents *= 10;
    }
  }
  if (!units.has_value() || !cents.has_value()) {
    return std::nullopt;
  }
  const std::int64_t hundredths = (*units * 100) + *cents;
  return OneCAmount{.hundredths = negative ? -hundredths : hundredths};
}

// "2020-03-05T14:05:00".
std::optional<OneCDateTime> ParseOneCDate(std::string_view text) {
  constexpr std::size_t kDateLength = 10;
  constexpr std::size_t kLength = 19;
  if (text.size() != kLength || text.at(kDateLength) != 'T' ||
      text.at(13) != ':' || text.at(16) != ':') {
    return std::nullopt;
  }
  const core::Result<std::chrono::year_month_day> date =
      core::ParseDate(text.substr(0, kDateLength));
  const std::optional<std::int64_t> hours = ParseDigits(text.substr(11, 2));
  const std::optional<std::int64_t> minutes = ParseDigits(text.substr(14, 2));
  const std::optional<std::int64_t> seconds = ParseDigits(text.substr(17, 2));
  if (!date || !hours || !minutes || !seconds || *hours > 23 || *minutes > 59 ||
      *seconds > 59) {
    return std::nullopt;
  }
  return OneCDateTime{
      .date = *date,
      .time = std::chrono::hours(*hours) + std::chrono::minutes(*minutes) +
              std::chrono::seconds(*seconds),
  };
}

// Reads the fields of one object. The first problem is kept and the
// readers return defaults after it, so an object is read field by field
// without checking each one; Finish() reports the problem.
class ObjectFields {
 public:
  ObjectFields(std::string_view type, const Fields& fields)
      : type_(type), fields_(&fields) {}

  std::string Text(std::string_view name) {
    const auto found = fields_->find(name);
    if (found == fields_->end()) {
      Fail(std::format("no field {}", name));
      return {};
    }
    return found->second;
  }

  OneCRef Ref(std::string_view name) {
    std::string text = Text(name);
    if (text == kEmptyRef) {
      return {};
    }
    if (!error_.has_value() && !IsUuid(text)) {
      Fail(std::format("{} '{}' is not a reference", name, text));
    }
    return text;
  }

  bool Bool(std::string_view name) {
    const std::string text = Text(name);
    if (text != "true" && text != "false" && !error_.has_value()) {
      Fail(std::format("{} '{}' is not true or false", name, text));
    }
    return text == "true";
  }

  OneCAmount Amount(std::string_view name) {
    const std::string text = Text(name);
    const std::optional<OneCAmount> amount = ParseOneCAmount(text);
    if (!amount.has_value() && !error_.has_value()) {
      Fail(std::format("{} '{}' is not an amount with at most two decimals",
                       name, text));
    }
    return amount.value_or(OneCAmount{});
  }

  OneCDateTime Date() {
    const std::string text = Text("Date");
    const std::optional<OneCDateTime> date = ParseOneCDate(text);
    if (!date.has_value() && !error_.has_value()) {
      Fail(std::format("Date '{}' is not a date and time", text));
    }
    return date.value_or(OneCDateTime{});
  }

  void Fail(std::string problem) {
    if (!error_.has_value()) {
      const auto ref = fields_->find("Ref");
      error_ =
          BackupError(
              std::format("{}{}{}: {}", type_, ref == fields_->end() ? "" : " ",
                          ref == fields_->end() ? "" : ref->second, problem))
              .error();
    }
  }

  [[nodiscard]] core::Status Finish() const {
    if (error_.has_value()) {
      return std::unexpected(*error_);
    }
    return {};
  }

 private:
  std::string_view type_;
  const Fields* fields_;
  std::optional<core::Error> error_;
};

std::optional<OneCOperationType> ParseOperationType(std::string_view text) {
  if (text == "Расход") {
    return OneCOperationType::kExpense;
  }
  if (text == "Доход") {
    return OneCOperationType::kIncome;
  }
  if (text == "Перевод") {
    return OneCOperationType::kTransfer;
  }
  if (text == "Долги") {
    return OneCOperationType::kDebt;
  }
  if (text == "Сторно") {
    return OneCOperationType::kReversal;
  }
  return std::nullopt;
}

std::optional<OneCDebtType> ParseDebtType(std::string_view text) {
  if (text.empty()) {
    return OneCDebtType::kNone;
  }
  if (text == "Дебет") {
    return OneCDebtType::kDebit;
  }
  if (text == "Кредит") {
    return OneCDebtType::kCredit;
  }
  if (text == "Списание") {
    return OneCDebtType::kWriteOff;
  }
  if (text == "Зачисление") {
    return OneCDebtType::kAccrual;
  }
  if (text == "Взаимозачет") {
    return OneCDebtType::kOffset;
  }
  return std::nullopt;
}

core::Status AddObject(std::string_view type, const Fields& fields,
                       OneCBackup& backup) {
  ObjectFields read(type, fields);
  if (type == "CatalogObject.Валюты") {
    backup.currencies.push_back({
        .ref = read.Ref("Ref"),
        .code = read.Text("Code"),
        .name = read.Text("Description"),
        .deleted = read.Bool("DeletionMark"),
    });
  } else if (type == "CatalogObject.Кошельки") {
    backup.wallets.push_back({
        .ref = read.Ref("Ref"),
        .name = read.Text("Code"),
        .currency = read.Ref("Валюта"),
        .deleted = read.Bool("DeletionMark"),
        .expenses = read.Bool("ОперацииРасход"),
        .incomes = read.Bool("ОперацииДоход"),
        .transfers = read.Bool("ОперацииПеревод"),
        .debts = read.Bool("ОперацииДолги"),
    });
  } else if (type == "CatalogObject.Статьи") {
    backup.categories.push_back({
        .ref = read.Ref("Ref"),
        .parent = read.Ref("Parent"),
        .name = read.Text("Code"),
        .is_folder = read.Bool("IsFolder"),
        .expense = read.Bool("Расходная"),
        .income = read.Bool("Доходная"),
        .deleted = read.Bool("DeletionMark"),
    });
  } else if (type == "CatalogObject.ФизЛица" || type == "CatalogObject.Метки") {
    (type == "CatalogObject.ФизЛица" ? backup.people : backup.labels)
        .push_back({
            .ref = read.Ref("Ref"),
            .name = read.Text("Code"),
            .deleted = read.Bool("DeletionMark"),
        });
  } else if (type == "DocumentObject.ВводОстатков") {
    backup.opening_balances.push_back({
        .ref = read.Ref("Ref"),
        .date = read.Date(),
        .deleted = read.Bool("DeletionMark"),
        .posted = read.Bool("Posted"),
        .wallet = read.Ref("Кошелек"),
        .amount = read.Amount("Сумма"),
        .comment = read.Text("Комментарий"),
    });
  } else if (type == "DocumentObject.Операция") {
    const std::string type_text = read.Text("ТипОперации");
    const std::string debt_text = read.Text("ТипДолга");
    const std::optional<OneCOperationType> operation_type =
        ParseOperationType(type_text);
    const std::optional<OneCDebtType> debt_type = ParseDebtType(debt_text);
    if (!operation_type.has_value()) {
      read.Fail(std::format("unknown ТипОперации '{}'", type_text));
    } else if (!debt_type.has_value()) {
      read.Fail(std::format("unknown ТипДолга '{}'", debt_text));
    }
    backup.operations.push_back({
        .ref = read.Ref("Ref"),
        .date = read.Date(),
        .deleted = read.Bool("DeletionMark"),
        .posted = read.Bool("Posted"),
        .type = operation_type.value_or(OneCOperationType::kExpense),
        .debt_type = debt_type.value_or(OneCDebtType::kNone),
        .wallet = read.Ref("Кошелек"),
        .category = read.Ref("Статья"),
        .currency = read.Ref("Валюта"),
        .amount = read.Amount("Сумма"),
        .comment = read.Text("Комментарий"),
        .receiver_wallet = read.Ref("КошелекПриемник"),
        .receiver_amount = read.Amount("СуммаПриемник"),
        .person = read.Ref("ФизЛицо"),
        .label = read.Ref("Метка"),
        .sender_label = read.Ref("МеткаОтправитель"),
        .joint = read.Bool("ОбщиеЗатраты"),
        .joint_amount = read.Amount("СуммаОбщиеЗатраты"),
        .debt_amount = read.Amount("СуммаДолг"),
        .basis = read.Ref("Основание"),
    });
  } else if (!type.starts_with("ConstantValueManager.") &&
             type != "CatalogObject.ШаблоныЧтенияСМС") {
    return BackupError(std::format("unknown object type '{}'", type));
  }
  return read.Finish();
}

// Reads the next token, or the end of the document as an error: inside the
// table every element must be closed first.
core::Result<XmlToken> NextInside(XmlReader& reader) {
  core::Result<XmlToken> token = reader.Next();
  if (token && token->event == XmlEvent::kEndOfDocument) {
    return BackupError("the table ends early");
  }
  return token;
}

// Skips the rest of an element whose start was just read.
core::Status SkipElement(XmlReader& reader) {
  for (int depth = 1; depth > 0;) {
    const core::Result<XmlToken> token = NextInside(reader);
    if (!token) {
      return std::unexpected(token.error());
    }
    if (token->event == XmlEvent::kStartElement) {
      ++depth;
    } else if (token->event == XmlEvent::kEndElement) {
      --depth;
    }
  }
  return {};
}

// Reads the fields of a Value element whose start was just read: leaf
// elements with text.
core::Result<Fields> ReadFields(XmlReader& reader, std::string_view type) {
  Fields fields;
  std::optional<std::string> field;  // the open field
  std::string text;
  while (true) {
    core::Result<XmlToken> token = NextInside(reader);
    if (!token) {
      return std::unexpected(token.error());
    }
    switch (token->event) {
      case XmlEvent::kStartElement:
        if (field.has_value()) {
          return BackupError(
              std::format("{}: an element inside field {}", type, *field));
        }
        field = std::string(LocalName(token->name));
        text.clear();
        break;
      case XmlEvent::kText:
        if (field.has_value()) {
          text += token->text;
        } else if (!std::ranges::all_of(token->text, [](char c) {
                     return c == ' ' || c == '\t' || c == '\r' || c == '\n';
                   })) {
          return BackupError(std::format("{}: text between fields", type));
        }
        break;
      case XmlEvent::kEndElement:
        if (!field.has_value()) {
          return fields;  // the end of Value
        }
        if (!fields.emplace(std::move(*field), std::move(text)).second) {
          return BackupError(std::format("{}: field {} appears twice", type,
                                         LocalName(token->name)));
        }
        field.reset();
        text.clear();
        break;
      case XmlEvent::kEndOfDocument:
        break;  // NextInside() never returns it
    }
  }
}

// Reads a row whose start was just read: one Value element.
core::Status ReadRow(XmlReader& reader, OneCBackup& backup) {
  bool has_value = false;
  while (true) {
    const core::Result<XmlToken> token = NextInside(reader);
    if (!token) {
      return std::unexpected(token.error());
    }
    if (token->event == XmlEvent::kEndElement) {
      return has_value ? core::Status() : BackupError("a row without a Value");
    }
    if (token->event != XmlEvent::kStartElement) {
      continue;  // whitespace between elements
    }
    if (LocalName(token->name) != "Value" || has_value) {
      return BackupError(std::format("a row holds <{}>", token->name));
    }
    has_value = true;
    const std::optional<std::string_view> type_name =
        token->Attribute("xsi:type");
    if (!type_name.has_value()) {
      return BackupError("a Value without xsi:type");
    }
    const std::string type(LocalName(*type_name));
    const core::Result<Fields> fields = ReadFields(reader, type);
    if (!fields) {
      return std::unexpected(fields.error());
    }
    if (core::Status added = AddObject(type, *fields, backup); !added) {
      return added;
    }
  }
}

}  // namespace

core::Result<OneCBackup> ReadOneCBackup(std::string_view xml) {
  XmlReader reader(xml);
  core::Result<XmlToken> root = reader.Next();
  if (!root) {
    return std::unexpected(root.error());
  }
  if (root->event != XmlEvent::kStartElement ||
      LocalName(root->name) != "ValueTable") {
    return BackupError("this is not a backup of the old app: no ValueTable");
  }
  OneCBackup backup;
  while (true) {
    const core::Result<XmlToken> token = NextInside(reader);
    if (!token) {
      return std::unexpected(token.error());
    }
    if (token->event == XmlEvent::kEndElement) {
      break;  // </ValueTable>
    }
    if (token->event != XmlEvent::kStartElement) {
      continue;
    }
    const std::string_view name = LocalName(token->name);
    if (name != "row" && name != "column") {
      return BackupError(
          std::format("unexpected <{}> in the table", token->name));
    }
    core::Status status =
        name == "row" ? ReadRow(reader, backup) : SkipElement(reader);
    if (!status) {
      return std::unexpected(std::move(status).error());
    }
  }
  if (const core::Result<XmlToken> end = reader.Next(); !end) {
    return std::unexpected(end.error());
  }
  return backup;
}

}  // namespace mymoney::importer
