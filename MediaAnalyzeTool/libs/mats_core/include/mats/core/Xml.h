#pragma once
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mats {

// Minimal non-validating XML DOM (enough for DASH MPD, config files, SMIL, HLS-adjacent metadata).
struct XmlNode {
  std::string name;
  std::vector<std::pair<std::string, std::string>> attributes;
  std::vector<XmlNode> children;
  std::string text;  // concatenated character data directly inside this element

  const std::string* attr(const std::string& key) const;
  std::string attr(const std::string& key, const std::string& def) const;
  const XmlNode* child(const std::string& name) const;  // first child with local name (namespace prefix ignored)
  std::vector<const XmlNode*> childrenNamed(const std::string& name) const;
  std::string localName() const;  // strips "ns:" prefix
};

class XmlDocument {
 public:
  bool parse(const std::string& text, std::string* error = nullptr);
  const XmlNode& root() const { return root_; }
  XmlNode& root() { return root_; }
  std::string dump() const;

 private:
  XmlNode root_;
};

}  // namespace mats
