#include "mats/core/Xml.h"

#include <cctype>
#include <cstdlib>

#include "mats/core/StringUtil.h"

namespace mats {

const std::string* XmlNode::attr(const std::string& key) const {
  for (const auto& a : attributes) {
    if (a.first == key) return &a.second;
    // match ignoring namespace prefix on the attribute
    size_t c = a.first.find(':');
    if (c != std::string::npos && a.first.compare(c + 1, std::string::npos, key) == 0) return &a.second;
  }
  return nullptr;
}
std::string XmlNode::attr(const std::string& key, const std::string& def) const {
  const std::string* v = attr(key);
  return v ? *v : def;
}
std::string XmlNode::localName() const {
  size_t c = name.find(':');
  return c == std::string::npos ? name : name.substr(c + 1);
}
const XmlNode* XmlNode::child(const std::string& n) const {
  for (const auto& c : children)
    if (c.name == n || c.localName() == n) return &c;
  return nullptr;
}
std::vector<const XmlNode*> XmlNode::childrenNamed(const std::string& n) const {
  std::vector<const XmlNode*> out;
  for (const auto& c : children)
    if (c.name == n || c.localName() == n) out.push_back(&c);
  return out;
}

namespace {
class XmlParser {
 public:
  XmlParser(const std::string& s) : s_(s) {}
  bool parse(XmlNode* root, std::string* err) {
    skipMisc();
    if (pos_ >= s_.size() || s_[pos_] != '<') return fail(err, "expected root element");
    if (!element(root, err)) return false;
    skipMisc();
    return true;
  }

 private:
  bool fail(std::string* err, const char* msg) {
    if (err) *err = strf("%s at offset %zu", msg, pos_);
    return false;
  }
  void skipWs() {
    while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
  }
  // skips whitespace, comments, processing instructions, doctype
  void skipMisc() {
    while (true) {
      skipWs();
      if (s_.compare(pos_, 4, "<!--") == 0) {
        size_t e = s_.find("-->", pos_ + 4);
        pos_ = e == std::string::npos ? s_.size() : e + 3;
      } else if (s_.compare(pos_, 2, "<?") == 0) {
        size_t e = s_.find("?>", pos_ + 2);
        pos_ = e == std::string::npos ? s_.size() : e + 2;
      } else if (s_.compare(pos_, 9, "<!DOCTYPE") == 0) {
        int depth = 0;
        while (pos_ < s_.size()) {
          char c = s_[pos_++];
          if (c == '[') ++depth;
          else if (c == ']') --depth;
          else if (c == '>' && depth <= 0) break;
        }
      } else break;
    }
  }
  static void decodeEntities(std::string& text) {
    if (text.find('&') == std::string::npos) return;
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] != '&') {
        out.push_back(text[i]);
        continue;
      }
      size_t semi = text.find(';', i);
      if (semi == std::string::npos || semi - i > 10) {
        out.push_back('&');
        continue;
      }
      std::string ent = text.substr(i + 1, semi - i - 1);
      if (ent == "amp") out.push_back('&');
      else if (ent == "lt") out.push_back('<');
      else if (ent == "gt") out.push_back('>');
      else if (ent == "quot") out.push_back('"');
      else if (ent == "apos") out.push_back('\'');
      else if (!ent.empty() && ent[0] == '#') {
        uint32_t cp = (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')) ? uint32_t(std::strtoul(ent.c_str() + 2, nullptr, 16))
                                                                             : uint32_t(std::strtoul(ent.c_str() + 1, nullptr, 10));
        if (cp < 0x80) out.push_back(char(cp));
        else if (cp < 0x800) { out.push_back(char(0xC0 | (cp >> 6))); out.push_back(char(0x80 | (cp & 0x3F))); }
        else if (cp < 0x10000) { out.push_back(char(0xE0 | (cp >> 12))); out.push_back(char(0x80 | ((cp >> 6) & 0x3F))); out.push_back(char(0x80 | (cp & 0x3F))); }
        else { out.push_back(char(0xF0 | (cp >> 18))); out.push_back(char(0x80 | ((cp >> 12) & 0x3F))); out.push_back(char(0x80 | ((cp >> 6) & 0x3F))); out.push_back(char(0x80 | (cp & 0x3F))); }
      } else {
        out += "&" + ent + ";";
      }
      i = semi;
    }
    text.swap(out);
  }
  bool name(std::string* out) {
    size_t start = pos_;
    while (pos_ < s_.size()) {
      char c = s_[pos_];
      if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':' || c == '-' || c == '.' || (unsigned char)c >= 0x80) ++pos_;
      else break;
    }
    if (pos_ == start) return false;
    *out = s_.substr(start, pos_ - start);
    return true;
  }
  bool element(XmlNode* node, std::string* err) {
    ++pos_;  // '<'
    if (!name(&node->name)) return fail(err, "bad element name");
    // attributes
    while (true) {
      skipWs();
      if (pos_ >= s_.size()) return fail(err, "unterminated tag");
      if (s_[pos_] == '/') {
        ++pos_;
        if (pos_ >= s_.size() || s_[pos_] != '>') return fail(err, "expected >");
        ++pos_;
        return true;  // self closing
      }
      if (s_[pos_] == '>') {
        ++pos_;
        break;
      }
      std::string an;
      if (!name(&an)) return fail(err, "bad attribute name");
      skipWs();
      if (pos_ >= s_.size() || s_[pos_] != '=') return fail(err, "expected =");
      ++pos_;
      skipWs();
      if (pos_ >= s_.size() || (s_[pos_] != '"' && s_[pos_] != '\'')) return fail(err, "expected quote");
      char q = s_[pos_++];
      size_t e = s_.find(q, pos_);
      if (e == std::string::npos) return fail(err, "unterminated attribute");
      std::string av = s_.substr(pos_, e - pos_);
      decodeEntities(av);
      node->attributes.emplace_back(an, av);
      pos_ = e + 1;
    }
    // content
    while (true) {
      if (pos_ >= s_.size()) return fail(err, "unterminated element");
      if (s_[pos_] == '<') {
        if (s_.compare(pos_, 2, "</") == 0) {
          pos_ += 2;
          std::string closing;
          name(&closing);
          skipWs();
          if (pos_ >= s_.size() || s_[pos_] != '>') return fail(err, "expected > in closing tag");
          ++pos_;
          if (closing != node->name) return fail(err, "mismatched closing tag");
          node->text = trim(node->text);
          return true;
        }
        if (s_.compare(pos_, 4, "<!--") == 0) {
          size_t e = s_.find("-->", pos_ + 4);
          pos_ = e == std::string::npos ? s_.size() : e + 3;
          continue;
        }
        if (s_.compare(pos_, 9, "<![CDATA[") == 0) {
          size_t e = s_.find("]]>", pos_ + 9);
          if (e == std::string::npos) return fail(err, "unterminated CDATA");
          node->text += s_.substr(pos_ + 9, e - pos_ - 9);
          pos_ = e + 3;
          continue;
        }
        if (s_.compare(pos_, 2, "<?") == 0) {
          size_t e = s_.find("?>", pos_ + 2);
          pos_ = e == std::string::npos ? s_.size() : e + 2;
          continue;
        }
        node->children.emplace_back();
        if (!element(&node->children.back(), err)) return false;
      } else {
        size_t e = s_.find('<', pos_);
        if (e == std::string::npos) e = s_.size();
        std::string t = s_.substr(pos_, e - pos_);
        decodeEntities(t);
        node->text += t;
        pos_ = e;
      }
    }
  }
  const std::string& s_;
  size_t pos_ = 0;
};

void dumpNode(const XmlNode& n, std::string& out, int depth) {
  out.append(size_t(depth) * 2, ' ');
  out += "<" + n.name;
  for (const auto& a : n.attributes) out += " " + a.first + "=\"" + a.second + "\"";
  if (n.children.empty() && n.text.empty()) {
    out += "/>\n";
    return;
  }
  out += ">";
  if (!n.text.empty()) out += n.text;
  if (!n.children.empty()) {
    out += "\n";
    for (const auto& c : n.children) dumpNode(c, out, depth + 1);
    out.append(size_t(depth) * 2, ' ');
  }
  out += "</" + n.name + ">\n";
}
}  // namespace

bool XmlDocument::parse(const std::string& text, std::string* error) {
  root_ = XmlNode();
  XmlParser p(text);
  return p.parse(&root_, error);
}

std::string XmlDocument::dump() const {
  std::string out;
  dumpNode(root_, out, 0);
  return out;
}

}  // namespace mats
