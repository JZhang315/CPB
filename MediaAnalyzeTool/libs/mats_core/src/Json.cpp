#include "mats/core/Json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"

namespace mats {

namespace {
const Json& nullJson() {
  static const Json n;
  return n;
}

class Parser {
 public:
  Parser(const std::string& s) : s_(s) {}
  bool parse(Json* out, std::string* err) {
    skipWs();
    if (!value(out)) {
      if (err) *err = error_.empty() ? "parse error" : error_ + strf(" at offset %zu", pos_);
      return false;
    }
    skipWs();
    if (pos_ != s_.size()) {
      if (err) *err = strf("trailing characters at offset %zu", pos_);
      return false;
    }
    return true;
  }

 private:
  void skipWs() {
    while (pos_ < s_.size()) {
      char c = s_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos_;
      else if (c == '/' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '/') {  // tolerate // comments in configs
        while (pos_ < s_.size() && s_[pos_] != '\n') ++pos_;
      } else if (c == '/' && pos_ + 1 < s_.size() && s_[pos_ + 1] == '*') {
        pos_ += 2;
        while (pos_ + 1 < s_.size() && !(s_[pos_] == '*' && s_[pos_ + 1] == '/')) ++pos_;
        pos_ = std::min(pos_ + 2, s_.size());
      } else break;
    }
  }
  bool fail(const char* msg) {
    if (error_.empty()) error_ = msg;
    return false;
  }
  bool value(Json* out) {
    if (pos_ >= s_.size()) return fail("unexpected end");
    char c = s_[pos_];
    if (c == '{') return object(out);
    if (c == '[') return array(out);
    if (c == '"') {
      std::string str;
      if (!string(&str)) return false;
      *out = Json(std::move(str));
      return true;
    }
    if (c == 't' && s_.compare(pos_, 4, "true") == 0) { pos_ += 4; *out = Json(true); return true; }
    if (c == 'f' && s_.compare(pos_, 5, "false") == 0) { pos_ += 5; *out = Json(false); return true; }
    if (c == 'n' && s_.compare(pos_, 4, "null") == 0) { pos_ += 4; *out = Json(); return true; }
    if (c == '-' || (c >= '0' && c <= '9')) return number(out);
    return fail("unexpected character");
  }
  bool number(Json* out) {
    size_t start = pos_;
    if (s_[pos_] == '-') ++pos_;
    while (pos_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[pos_])) || s_[pos_] == '.' || s_[pos_] == 'e' ||
                                s_[pos_] == 'E' || s_[pos_] == '+' || s_[pos_] == '-'))
      ++pos_;
    std::string tok = s_.substr(start, pos_ - start);
    char* end = nullptr;
    double v = std::strtod(tok.c_str(), &end);
    if (!end || *end != '\0') return fail("bad number");
    *out = Json(v);
    return true;
  }
  bool hex4(uint32_t* v) {
    if (pos_ + 4 > s_.size()) return false;
    uint32_t r = 0;
    for (int i = 0; i < 4; ++i) {
      char c = s_[pos_++];
      r <<= 4;
      if (c >= '0' && c <= '9') r |= uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') r |= uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') r |= uint32_t(c - 'A' + 10);
      else return false;
    }
    *v = r;
    return true;
  }
  static void utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out.push_back(char(cp));
    else if (cp < 0x800) { out.push_back(char(0xC0 | (cp >> 6))); out.push_back(char(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { out.push_back(char(0xE0 | (cp >> 12))); out.push_back(char(0x80 | ((cp >> 6) & 0x3F))); out.push_back(char(0x80 | (cp & 0x3F))); }
    else { out.push_back(char(0xF0 | (cp >> 18))); out.push_back(char(0x80 | ((cp >> 12) & 0x3F))); out.push_back(char(0x80 | ((cp >> 6) & 0x3F))); out.push_back(char(0x80 | (cp & 0x3F))); }
  }
  bool string(std::string* out) {
    if (s_[pos_] != '"') return fail("expected string");
    ++pos_;
    while (pos_ < s_.size()) {
      char c = s_[pos_++];
      if (c == '"') return true;
      if (c == '\\') {
        if (pos_ >= s_.size()) return fail("bad escape");
        char e = s_[pos_++];
        switch (e) {
          case '"': out->push_back('"'); break;
          case '\\': out->push_back('\\'); break;
          case '/': out->push_back('/'); break;
          case 'b': out->push_back('\b'); break;
          case 'f': out->push_back('\f'); break;
          case 'n': out->push_back('\n'); break;
          case 'r': out->push_back('\r'); break;
          case 't': out->push_back('\t'); break;
          case 'u': {
            uint32_t cp;
            if (!hex4(&cp)) return fail("bad \\u escape");
            if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 6 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
              pos_ += 2;
              uint32_t lo;
              if (!hex4(&lo)) return fail("bad surrogate");
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            utf8(*out, cp);
            break;
          }
          default: return fail("bad escape");
        }
      } else {
        out->push_back(c);
      }
    }
    return fail("unterminated string");
  }
  bool array(Json* out) {
    ++pos_;
    *out = Json::array();
    skipWs();
    if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; return true; }
    while (true) {
      skipWs();
      Json v;
      if (!value(&v)) return false;
      out->push_back(std::move(v));
      skipWs();
      if (pos_ >= s_.size()) return fail("unterminated array");
      if (s_[pos_] == ',') { ++pos_; continue; }
      if (s_[pos_] == ']') { ++pos_; return true; }
      return fail("expected , or ]");
    }
  }
  bool object(Json* out) {
    ++pos_;
    *out = Json::object();
    skipWs();
    if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; }
    while (true) {
      skipWs();
      std::string key;
      if (pos_ >= s_.size() || s_[pos_] != '"') return fail("expected key");
      if (!string(&key)) return false;
      skipWs();
      if (pos_ >= s_.size() || s_[pos_] != ':') return fail("expected :");
      ++pos_;
      skipWs();
      Json v;
      if (!value(&v)) return false;
      (*out)[key] = std::move(v);
      skipWs();
      if (pos_ >= s_.size()) return fail("unterminated object");
      if (s_[pos_] == ',') { ++pos_; skipWs(); if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; return true; } continue; }
      if (s_[pos_] == '}') { ++pos_; return true; }
      return fail("expected , or }");
    }
  }
  const std::string& s_;
  size_t pos_ = 0;
  std::string error_;
};
}  // namespace

const Json* Json::find(const std::string& key) const {
  if (!isObject()) return nullptr;
  for (const auto& kv : obj_)
    if (kv.first == key) return &kv.second;
  return nullptr;
}
Json* Json::find(const std::string& key) {
  if (!isObject()) return nullptr;
  for (auto& kv : obj_)
    if (kv.first == key) return &kv.second;
  return nullptr;
}
const Json& Json::operator[](const std::string& key) const {
  const Json* j = find(key);
  return j ? *j : nullJson();
}
Json& Json::operator[](const std::string& key) {
  if (!isObject()) {
    type_ = Type::Object;
    obj_.clear();
  }
  for (auto& kv : obj_)
    if (kv.first == key) return kv.second;
  obj_.emplace_back(key, Json());
  return obj_.back().second;
}
void Json::erase(const std::string& key) {
  if (!isObject()) return;
  for (auto it = obj_.begin(); it != obj_.end(); ++it)
    if (it->first == key) {
      obj_.erase(it);
      return;
    }
}
std::string Json::get(const std::string& key, const std::string& def) const {
  const Json* j = find(key);
  return (j && j->isString()) ? j->str_ : def;
}
double Json::get(const std::string& key, double def) const {
  const Json* j = find(key);
  return (j && j->isNumber()) ? j->num_ : def;
}
int Json::get(const std::string& key, int def) const {
  const Json* j = find(key);
  return (j && j->isNumber()) ? int(j->num_) : def;
}
int64_t Json::get(const std::string& key, int64_t def) const {
  const Json* j = find(key);
  return (j && j->isNumber()) ? int64_t(j->num_) : def;
}
bool Json::get(const std::string& key, bool def) const {
  const Json* j = find(key);
  return (j && j->isBool()) ? j->bool_ : def;
}
const Json& Json::operator[](size_t i) const {
  if (!isArray() || i >= arr_.size()) return nullJson();
  return arr_[i];
}
Json& Json::operator[](size_t i) {
  if (!isArray()) {
    type_ = Type::Array;
    arr_.clear();
  }
  if (i >= arr_.size()) arr_.resize(i + 1);
  return arr_[i];
}

static void formatNumber(std::string& out, double v) {
  if (std::isnan(v) || std::isinf(v)) {
    out += "null";
    return;
  }
  if (v == std::floor(v) && std::fabs(v) < 1e15) {
    out += strf("%lld", static_cast<long long>(v));
    return;
  }
  char buf[64];
  snprintf(buf, sizeof(buf), "%.17g", v);
  // trim to shortest representation that round trips
  for (int prec = 6; prec <= 17; ++prec) {
    snprintf(buf, sizeof(buf), "%.*g", prec, v);
    if (std::strtod(buf, nullptr) == v) break;
  }
  out += buf;
}

void Json::dumpTo(std::string& out, int indent, int depth) const {
  auto newline = [&](int d) {
    if (indent < 0) return;
    out.push_back('\n');
    out.append(size_t(d) * size_t(indent), ' ');
  };
  switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Number: formatNumber(out, num_); break;
    case Type::String: out.push_back('"'); out += jsonEscape(str_); out.push_back('"'); break;
    case Type::Array:
      out.push_back('[');
      if (!arr_.empty()) {
        for (size_t i = 0; i < arr_.size(); ++i) {
          if (i) out.push_back(',');
          newline(depth + 1);
          arr_[i].dumpTo(out, indent, depth + 1);
        }
        newline(depth);
      }
      out.push_back(']');
      break;
    case Type::Object:
      out.push_back('{');
      if (!obj_.empty()) {
        for (size_t i = 0; i < obj_.size(); ++i) {
          if (i) out.push_back(',');
          newline(depth + 1);
          out.push_back('"');
          out += jsonEscape(obj_[i].first);
          out += indent < 0 ? "\":" : "\": ";
          obj_[i].second.dumpTo(out, indent, depth + 1);
        }
        newline(depth);
      }
      out.push_back('}');
      break;
  }
}

std::string Json::dump(int indent) const {
  std::string out;
  dumpTo(out, indent, 0);
  return out;
}

Json Json::parse(const std::string& text, std::string* error) {
  Json out;
  Parser p(text);
  if (!p.parse(&out, error)) return Json();
  return out;
}

bool Json::parseFile(const std::string& path, Json* out, std::string* error) {
  std::string text;
  Status st = readTextFile(path, &text);
  if (!st) {
    if (error) *error = st.message();
    return false;
  }
  std::string err;
  Json j = Json::parse(text, &err);
  if (!err.empty()) {
    if (error) *error = err;
    return false;
  }
  *out = std::move(j);
  return true;
}

bool Json::writeFile(const std::string& path, int indent) const { return writeTextFile(path, dump(indent) + "\n").ok(); }

bool Json::operator==(const Json& o) const {
  if (type_ != o.type_) return false;
  switch (type_) {
    case Type::Null: return true;
    case Type::Bool: return bool_ == o.bool_;
    case Type::Number: return num_ == o.num_;
    case Type::String: return str_ == o.str_;
    case Type::Array: return arr_ == o.arr_;
    case Type::Object: return obj_ == o.obj_;
  }
  return false;
}

}  // namespace mats
