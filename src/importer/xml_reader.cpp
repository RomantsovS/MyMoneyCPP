#include "importer/xml_reader.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "core/error.h"

namespace mymoney::importer {
namespace {

constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
constexpr std::string_view kSpace = " \t\r\n";
constexpr std::string_view kCdataStart = "<![CDATA[";

bool IsSpace(char c) { return kSpace.contains(c); }

// A name ends at whitespace or at one of the characters that follow it.
bool EndsName(char c) {
  return IsSpace(c) || c == '/' || c == '>' || c == '=' || c == '<';
}

core::Error XmlError(std::size_t offset, std::string_view problem) {
  return core::Error{
      .code = core::ErrorCode::kInvalidArgument,
      .message = std::format("XML error at byte {}: {}", offset, problem),
  };
}

// Appends `code_point` as UTF-8. Precondition: a valid Unicode scalar value.
void AppendUtf8(std::string& out, char32_t code_point) {
  const auto byte = [](char32_t bits) { return static_cast<char>(bits); };
  if (code_point < 0x80) {
    out += byte(code_point);
  } else if (code_point < 0x800) {
    out += byte(0xC0U | (code_point >> 6U));
    out += byte(0x80U | (code_point & 0x3FU));
  } else if (code_point < 0x10000) {
    out += byte(0xE0U | (code_point >> 12U));
    out += byte(0x80U | ((code_point >> 6U) & 0x3FU));
    out += byte(0x80U | (code_point & 0x3FU));
  } else {
    out += byte(0xF0U | (code_point >> 18U));
    out += byte(0x80U | ((code_point >> 12U) & 0x3FU));
    out += byte(0x80U | ((code_point >> 6U) & 0x3FU));
    out += byte(0x80U | (code_point & 0x3FU));
  }
}

// The character of a reference "#1046" or "#x416" (without '&' and ';').
std::optional<char32_t> CharacterReference(std::string_view reference) {
  int base = 10;
  reference.remove_prefix(1);  // '#'
  if (reference.starts_with('x')) {
    base = 16;
    reference.remove_prefix(1);
  }
  std::uint32_t value = 0;
  const char* const last = std::to_address(reference.end());
  const auto [end, error] =
      std::from_chars(std::to_address(reference.begin()), last, value, base);
  const bool surrogate = value >= 0xD800 && value <= 0xDFFF;
  if (reference.empty() || error != std::errc() || end != last || value == 0 ||
      value > 0x10FFFF || surrogate) {
    return std::nullopt;
  }
  return static_cast<char32_t>(value);
}

// `raw` with its entities and character references replaced; `offset` is
// where `raw` starts in the document, for errors.
core::Result<std::string> Decode(std::string_view raw, std::size_t offset) {
  std::string out;
  out.reserve(raw.size());
  std::size_t pos = 0;
  while (pos < raw.size()) {
    const std::size_t amp = raw.find('&', pos);
    out += raw.substr(pos, amp - pos);
    if (amp == std::string_view::npos) {
      break;
    }
    const std::size_t semicolon = raw.find(';', amp);
    if (semicolon == std::string_view::npos) {
      return std::unexpected(XmlError(offset + amp, "'&' without ';'"));
    }
    const std::string_view name = raw.substr(amp + 1, semicolon - amp - 1);
    if (name == "lt") {
      out += '<';
    } else if (name == "gt") {
      out += '>';
    } else if (name == "amp") {
      out += '&';
    } else if (name == "quot") {
      out += '"';
    } else if (name == "apos") {
      out += '\'';
    } else if (const std::optional<char32_t> code_point =
                   name.starts_with('#') ? CharacterReference(name)
                                         : std::nullopt) {
      AppendUtf8(out, *code_point);
    } else {
      return std::unexpected(
          XmlError(offset + amp, std::format("unknown entity '&{};'", name)));
    }
    pos = semicolon + 1;
  }
  return out;
}

XmlToken MakeToken(XmlEvent event, std::string_view name,
                   std::string text = {}) {
  return XmlToken{
      .event = event,
      .name = name,
      .attributes = {},
      .text = std::move(text),
  };
}

}  // namespace

std::optional<std::string_view> XmlToken::Attribute(
    std::string_view attribute_name) const {
  const auto found =
      std::ranges::find(attributes, attribute_name, &XmlAttribute::name);
  if (found == attributes.end()) {
    return std::nullopt;
  }
  return found->value;
}

std::string_view LocalName(std::string_view name) {
  const std::size_t colon = name.find(':');
  return colon == std::string_view::npos ? name : name.substr(colon + 1);
}

XmlReader::XmlReader(std::string_view text) : text_(text) {
  if (text_.starts_with(kByteOrderMark)) {
    pos_ = kByteOrderMark.size();
  }
}

core::Result<XmlToken> XmlReader::Next() {
  if (pending_end_.has_value()) {
    XmlToken token = MakeToken(XmlEvent::kEndElement, *pending_end_);
    pending_end_.reset();
    open_.pop_back();
    root_closed_ = open_.empty();
    return token;
  }
  while (pos_ < text_.size()) {
    if (Peek() == '<') {
      core::Result<XmlToken> token = ReadMarkup();
      if (!token || token->event != XmlEvent::kEndOfDocument) {
        return token;
      }
      continue;  // skipped a comment or a processing instruction
    }
    const std::size_t start = pos_;
    pos_ = std::min(text_.find('<', pos_), text_.size());
    const std::string_view raw = text_.substr(start, pos_ - start);
    if (open_.empty()) {
      if (!std::ranges::all_of(raw, IsSpace)) {
        return std::unexpected(
            XmlError(start, "text outside the root element"));
      }
      continue;
    }
    return Decode(raw, start).transform([](std::string text) {
      return MakeToken(XmlEvent::kText, {}, std::move(text));
    });
  }
  if (!open_.empty()) {
    return std::unexpected(
        ErrorHere(std::format("the document ends inside <{}>", open_.back())));
  }
  if (!root_closed_) {
    return std::unexpected(ErrorHere("no root element"));
  }
  return XmlToken{};
}

// At '<'. Returns kEndOfDocument (a placeholder) after skipping a comment or
// a processing instruction.
core::Result<XmlToken> XmlReader::ReadMarkup() {
  const std::string_view rest = text_.substr(pos_);
  const auto skip_to = [&](std::string_view end) -> core::Result<XmlToken> {
    const std::size_t found = text_.find(end, pos_);
    if (found == std::string_view::npos) {
      return std::unexpected(
          ErrorHere(std::format("no '{}' after this point", end)));
    }
    pos_ = found + end.size();
    return XmlToken{};
  };
  if (rest.starts_with("<?")) {
    return skip_to("?>");
  }
  if (rest.starts_with("<!--")) {
    return skip_to("-->");
  }
  if (rest.starts_with(kCdataStart)) {
    if (open_.empty()) {
      return std::unexpected(ErrorHere("CDATA outside the root element"));
    }
    const std::size_t start = pos_ + kCdataStart.size();
    const std::size_t end = text_.find("]]>", start);
    if (end == std::string_view::npos) {
      return std::unexpected(ErrorHere("a CDATA section without ']]>'"));
    }
    pos_ = end + 3;
    return MakeToken(XmlEvent::kText, {},
                     std::string(text_.substr(start, end - start)));
  }
  if (rest.starts_with("<!")) {
    return std::unexpected(
        ErrorHere("DOCTYPE and other declarations are not supported"));
  }
  if (rest.starts_with("</")) {
    return ReadEndElement();
  }
  return ReadStartElement();
}

core::Result<XmlToken> XmlReader::ReadStartElement() {
  const std::size_t start = pos_;
  ++pos_;  // '<'
  const core::Result<std::string_view> name = ReadName();
  if (!name) {
    return std::unexpected(name.error());
  }
  if (root_closed_) {
    return std::unexpected(XmlError(start, "a second root element"));
  }
  XmlToken token = MakeToken(XmlEvent::kStartElement, *name);
  while (true) {
    SkipSpace();
    if (pos_ >= text_.size()) {
      return std::unexpected(
          XmlError(start, std::format("<{}> is not closed with '>'", *name)));
    }
    if (text_.substr(pos_).starts_with("/>")) {
      pos_ += 2;
      pending_end_ = *name;
      break;
    }
    if (Peek() == '>') {
      ++pos_;
      break;
    }
    const core::Result<std::string_view> attribute = ReadName();
    if (!attribute) {
      return std::unexpected(attribute.error());
    }
    SkipSpace();
    if (Peek() != '=') {
      return std::unexpected(
          ErrorHere(std::format("attribute '{}' has no '=value'", *attribute)));
    }
    ++pos_;
    SkipSpace();
    const char quote = Peek();
    if (quote != '"' && quote != '\'') {
      return std::unexpected(ErrorHere(
          std::format("the value of '{}' is not quoted", *attribute)));
    }
    const std::size_t value_start = pos_ + 1;
    const std::size_t value_end = text_.find(quote, value_start);
    if (value_end == std::string_view::npos) {
      return std::unexpected(ErrorHere(
          std::format("the value of '{}' is not closed", *attribute)));
    }
    const std::string_view raw =
        text_.substr(value_start, value_end - value_start);
    if (raw.contains('<')) {
      return std::unexpected(
          ErrorHere(std::format("'<' in the value of '{}'", *attribute)));
    }
    core::Result<std::string> value = Decode(raw, value_start);
    if (!value) {
      return std::unexpected(value.error());
    }
    token.attributes.push_back(
        {.name = std::string(*attribute), .value = std::move(*value)});
    pos_ = value_end + 1;
  }
  open_.push_back(*name);
  return token;
}

core::Result<XmlToken> XmlReader::ReadEndElement() {
  const std::size_t start = pos_;
  pos_ += 2;  // "</"
  const core::Result<std::string_view> name = ReadName();
  if (!name) {
    return std::unexpected(name.error());
  }
  SkipSpace();
  if (Peek() != '>') {
    return std::unexpected(
        XmlError(start, std::format("</{}> is not closed with '>'", *name)));
  }
  ++pos_;
  if (open_.empty() || open_.back() != *name) {
    return std::unexpected(XmlError(
        start, open_.empty() ? std::format("</{}> closes no element", *name)
                             : std::format("</{}> does not close <{}>", *name,
                                           open_.back())));
  }
  open_.pop_back();
  root_closed_ = open_.empty();
  return MakeToken(XmlEvent::kEndElement, *name);
}

core::Result<std::string_view> XmlReader::ReadName() {
  const std::size_t start = pos_;
  while (pos_ < text_.size() && !EndsName(Peek())) {
    ++pos_;
  }
  if (pos_ == start) {
    return std::unexpected(ErrorHere("a name is missing"));
  }
  return text_.substr(start, pos_ - start);
}

char XmlReader::Peek() const {
  return pos_ < text_.size() ? text_.at(pos_) : '\0';
}

void XmlReader::SkipSpace() {
  while (IsSpace(Peek())) {
    ++pos_;
  }
}

core::Error XmlReader::ErrorHere(std::string_view problem) const {
  return XmlError(pos_, problem);
}

}  // namespace mymoney::importer
