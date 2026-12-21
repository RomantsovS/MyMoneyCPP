#ifndef MYMONEY_IMPORTER_XML_READER_H_
#define MYMONEY_IMPORTER_XML_READER_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"

namespace mymoney::importer {

// What XmlReader::Next() found.
enum class XmlEvent : std::uint8_t {
  kStartElement,  // <name ...> or <name .../> (an end follows at once)
  kEndElement,    // </name>
  kText,          // text or a CDATA section inside an element
  kEndOfDocument,
};

struct XmlAttribute {
  std::string name;   // as written, with its prefix: "xsi:type"
  std::string value;  // entities decoded

  friend bool operator==(const XmlAttribute&, const XmlAttribute&) = default;
};

struct XmlToken {
  XmlEvent event = XmlEvent::kEndOfDocument;
  // The element's name as written, with its prefix ("d3p1:Ref"), for start
  // and end elements; it points into the reader's text.
  std::string_view name;
  std::vector<XmlAttribute> attributes;  // start elements only
  std::string text;                      // text only; entities decoded

  // The value of the attribute named exactly `attribute_name`, if any.
  [[nodiscard]] std::optional<std::string_view> Attribute(
      std::string_view attribute_name) const;
};

// A small XML pull reader for the old app's backup (ADR-0026): the subset
// that file uses, read one token at a time, so a large file needs no tree in
// memory. It reads elements with attributes, text, the five predefined
// entities and numeric character references, and CDATA sections; it skips an
// XML declaration, processing instructions, comments and a UTF-8 byte order
// mark. It checks that elements nest and that there is one root element.
// Namespaces are not resolved: names keep their prefix (LocalName() drops
// it). A DOCTYPE is refused. The text must outlive the reader.
class XmlReader {
 public:
  explicit XmlReader(std::string_view text);

  // The next token; kEndOfDocument once the root element is closed and only
  // whitespace, comments or processing instructions follow. Malformed XML is
  // kInvalidArgument with the byte offset of the problem.
  [[nodiscard]] core::Result<XmlToken> Next();

 private:
  [[nodiscard]] core::Result<XmlToken> ReadMarkup();
  [[nodiscard]] core::Result<XmlToken> ReadStartElement();
  [[nodiscard]] core::Result<XmlToken> ReadEndElement();
  [[nodiscard]] core::Result<std::string_view> ReadName();
  // The character at the reading position; '\0' at the end of the text.
  [[nodiscard]] char Peek() const;
  void SkipSpace();
  [[nodiscard]] core::Error ErrorHere(std::string_view problem) const;

  std::string_view text_;
  std::size_t pos_ = 0;
  std::vector<std::string_view> open_;  // the open elements, outermost first
  // The name of a self-closing element, whose end comes next.
  std::optional<std::string_view> pending_end_;
  bool root_closed_ = false;
};

// "d3p1:Ref" -> "Ref"; a name without a prefix stays as it is.
[[nodiscard]] std::string_view LocalName(std::string_view name);

}  // namespace mymoney::importer

#endif  // MYMONEY_IMPORTER_XML_READER_H_
