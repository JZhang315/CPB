#pragma once
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mats {

// Small self-contained JSON value (ordered objects, parse + dump). Used for reports, configs and QC profiles.
class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };
  using Array = std::vector<Json>;
  using Object = std::vector<std::pair<std::string, Json>>;  // insertion ordered

  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool b) : type_(Type::Bool), bool_(b) {}
  Json(int v) : type_(Type::Number), num_(v) {}
  Json(unsigned v) : type_(Type::Number), num_(v) {}
  Json(long v) : type_(Type::Number), num_(double(v)) {}
  Json(unsigned long v) : type_(Type::Number), num_(double(v)) {}
  Json(long long v) : type_(Type::Number), num_(double(v)) {}
  Json(unsigned long long v) : type_(Type::Number), num_(double(v)) {}
  Json(double v) : type_(Type::Number), num_(v) {}
  Json(float v) : type_(Type::Number), num_(v) {}
  Json(const char* s) : type_(Type::String), str_(s ? s : "") {}
  Json(std::string s) : type_(Type::String), str_(std::move(s)) {}
  Json(const Array& a) : type_(Type::Array), arr_(a) {}
  Json(Array&& a) : type_(Type::Array), arr_(std::move(a)) {}
  Json(const Object& o) : type_(Type::Object), obj_(o) {}
  Json(Object&& o) : type_(Type::Object), obj_(std::move(o)) {}

  static Json array() { return Json(Array()); }
  static Json object() { return Json(Object()); }
  static Json array(std::initializer_list<Json> items) { return Json(Array(items)); }

  Type type() const { return type_; }
  bool isNull() const { return type_ == Type::Null; }
  bool isBool() const { return type_ == Type::Bool; }
  bool isNumber() const { return type_ == Type::Number; }
  bool isString() const { return type_ == Type::String; }
  bool isArray() const { return type_ == Type::Array; }
  bool isObject() const { return type_ == Type::Object; }

  bool asBool(bool def = false) const { return isBool() ? bool_ : (isNumber() ? num_ != 0 : def); }
  double asDouble(double def = 0.0) const { return isNumber() ? num_ : def; }
  int asInt(int def = 0) const { return isNumber() ? int(num_) : def; }
  int64_t asInt64(int64_t def = 0) const { return isNumber() ? int64_t(num_) : def; }
  const std::string& asString() const { return str_; }
  std::string asString(const std::string& def) const { return isString() ? str_ : def; }
  const Array& asArray() const { return arr_; }
  Array& asArray() { return arr_; }
  const Object& asObject() const { return obj_; }
  Object& asObject() { return obj_; }

  size_t size() const { return isArray() ? arr_.size() : (isObject() ? obj_.size() : 0); }
  bool empty() const { return size() == 0; }

  // object access
  bool contains(const std::string& key) const { return find(key) != nullptr; }
  const Json* find(const std::string& key) const;
  Json* find(const std::string& key);
  const Json& operator[](const std::string& key) const;  // returns static null if missing
  Json& operator[](const std::string& key);              // converts to object, inserts if missing
  const Json& operator[](const char* key) const { return (*this)[std::string(key)]; }
  Json& operator[](const char* key) { return (*this)[std::string(key)]; }
  Json& set(const std::string& key, Json value) {
    (*this)[key] = std::move(value);
    return *this;
  }
  void erase(const std::string& key);
  // typed getters with default
  std::string get(const std::string& key, const std::string& def) const;
  std::string get(const std::string& key, const char* def) const { return get(key, std::string(def)); }
  double get(const std::string& key, double def) const;
  int get(const std::string& key, int def) const;
  int64_t get(const std::string& key, int64_t def) const;
  bool get(const std::string& key, bool def) const;

  // array access
  const Json& operator[](size_t i) const;
  Json& operator[](size_t i);
  const Json& operator[](int i) const { return (*this)[size_t(i)]; }
  Json& operator[](int i) { return (*this)[size_t(i)]; }
  Json& push_back(Json v) {
    if (!isArray()) {
      type_ = Type::Array;
      arr_.clear();
    }
    arr_.push_back(std::move(v));
    return *this;
  }
  const Json& at(size_t i) const { return (*this)[i]; }

  // serialisation
  std::string dump(int indent = -1) const;
  static Json parse(const std::string& text, std::string* error = nullptr);
  static bool parseFile(const std::string& path, Json* out, std::string* error = nullptr);
  bool writeFile(const std::string& path, int indent = 2) const;

  bool operator==(const Json& o) const;
  bool operator!=(const Json& o) const { return !(*this == o); }

 private:
  void dumpTo(std::string& out, int indent, int depth) const;
  Type type_ = Type::Null;
  bool bool_ = false;
  double num_ = 0.0;
  std::string str_;
  Array arr_;
  Object obj_;
};

}  // namespace mats
