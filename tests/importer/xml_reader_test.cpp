#include "importer/xml_reader.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "core/error.h"

namespace mymoney::importer {
namespace {

// The tokens of `xml` as text: "<a x=1>", "'text'", "</a>"; the error
// message in place of the token that failed.
std::vector<std::string> Tokens(std::string_view xml) {
  XmlReader reader(xml);
  std::vector<std::string> tokens;
  while (true) {
    const core::Result<XmlToken> token = reader.Next();
    if (!token) {
      tokens.push_back(token.error().message);
      return tokens;
    }
    switch (token->event) {
      case XmlEvent::kStartElement: {
        std::string text = "<" + std::string(token->name);
        for (const XmlAttribute& attribute : token->attributes) {
          text += " " + attribute.name + "=" + attribute.value;
        }
        tokens.push_back(text + ">");
        break;
      }
      case XmlEvent::kEndElement:
        tokens.push_back("</" + std::string(token->name) + ">");
        break;
      case XmlEvent::kText:
        tokens.push_back("'" + token->text + "'");
        break;
      case XmlEvent::kEndOfDocument:
        return tokens;
    }
  }
}

using Strings = std::vector<std::string>;

TEST(XmlReaderTest, ReadsElementsAttributesAndText) {
  EXPECT_EQ(Tokens(R"(<a x="1" y='два'><b>text</b><c/></a>)"),
            (Strings{"<a x=1 y=два>", "<b>", "'text'", "</b>", "<c>", "</c>",
                     "</a>"}));
}

// The backup starts with a byte order mark and a declaration, and its
// names keep their namespace prefix.
TEST(XmlReaderTest, SkipsTheDeclarationCommentsAndTheByteOrderMark) {
  EXPECT_EQ(Tokens("\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<!-- c -->"
                   "<t:a xsi:type=\"d:T\"><?pi?></t:a>\n<!-- end -->\n"),
            (Strings{"<t:a xsi:type=d:T>", "</t:a>"}));
}

TEST(XmlReaderTest, DecodesEntitiesAndCharacterReferences) {
  EXPECT_EQ(Tokens("<a v=\"&quot;&amp;&apos;\">&lt;&gt; &#1046;&#x416; "
                   "&#x1F600;<![CDATA[<raw &amp;>]]></a>"),
            (Strings{"<a v=\"&'>", "'<> ЖЖ \xF0\x9F\x98\x80'", "'<raw &amp;>'",
                     "</a>"}));
}

TEST(XmlReaderTest, FindsAttributesAndLocalNames) {
  XmlReader reader(R"(<d3p1:Value xsi:type="d3p1:CatalogObject.Валюты"/>)");
  const core::Result<XmlToken> token = reader.Next();
  ASSERT_TRUE(token);
  EXPECT_EQ(LocalName(token->name), "Value");
  EXPECT_EQ(token->Attribute("xsi:type"), "d3p1:CatalogObject.Валюты");
  EXPECT_EQ(token->Attribute("type"), std::nullopt);
  EXPECT_EQ(LocalName("plain"), "plain");
}

TEST(XmlReaderTest, MalformedXmlSaysWhereAndWhy) {
  // The XML and its error.
  const std::vector<std::pair<std::string_view, std::string_view>> cases = {
      {"<a><b></a>", "XML error at byte 6: </a> does not close <b>"},
      {"<a></a></b>", "XML error at byte 7: </b> closes no element"},
      {"<a>", "XML error at byte 3: the document ends inside <a>"},
      {"", "XML error at byte 0: no root element"},
      {"<a/><b/>", "XML error at byte 4: a second root element"},
      {"<a/>text", "XML error at byte 4: text outside the root element"},
      {"<a x=1/>", "XML error at byte 5: the value of 'x' is not quoted"},
      {"<a x/>", "XML error at byte 4: attribute 'x' has no '=value'"},
      {"<a x=\"1/>", "XML error at byte 5: the value of 'x' is not closed"},
      {"<a>&nbsp;</a>", "XML error at byte 3: unknown entity '&nbsp;'"},
      {"<a>&#xD800;</a>", "XML error at byte 3: unknown entity '&#xD800;'"},
      {"<a>&amp</a>", "XML error at byte 3: '&' without ';'"},
      {"<a><!-- x</a>", "XML error at byte 3: no '-->' after this point"},
      {
          "<!DOCTYPE a><a/>",
          "XML error at byte 0: DOCTYPE and other declarations are not "
          "supported",
      },
      {"<a><></a>", "XML error at byte 4: a name is missing"},
      {"<a", "XML error at byte 0: <a> is not closed with '>'"},
  };
  for (const auto& [xml, error] : cases) {
    EXPECT_EQ(Tokens(xml).back(), error) << xml;
  }
}

TEST(XmlReaderTest, ErrorsAreInvalidArgument) {
  XmlReader reader("<a>");
  ASSERT_TRUE(reader.Next());
  const core::Result<XmlToken> end = reader.Next();
  ASSERT_FALSE(end);
  EXPECT_EQ(end.error().code, core::ErrorCode::kInvalidArgument);
}

}  // namespace
}  // namespace mymoney::importer
