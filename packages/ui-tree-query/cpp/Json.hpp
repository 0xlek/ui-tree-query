#pragma once

#include <string>
#include <utility>
#include <vector>

namespace uitq {

struct JsonMember;

struct Json {
  enum class T { Null, Bool, Num, Str, Arr, Obj };

  T t = T::Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<JsonMember> o; // key/value pairs in insertion order

  static Json parse(const std::string &text);
  static Json number(double v);
  static Json string(std::string v);
  static Json boolean(bool v);
  static Json array();
  static Json object();

  std::string dump() const;
  const Json *get(const std::string &key) const;
  Json &set(const std::string &key, Json value);
  void push(Json value);

  bool isNum() const { return t == T::Num; }
  bool isStr() const { return t == T::Str; }
  bool isObj() const { return t == T::Obj; }
  bool isArr() const { return t == T::Arr; }
};

struct JsonMember {
  JsonMember(std::string k, Json v) : first(std::move(k)), second(std::move(v)) {}
  std::string first;
  Json second;
};

inline void Json::push(Json value) { a.push_back(std::move(value)); }

/// The first `max` bytes of UTF-8 text, cut back to a character boundary (never half a character).
inline std::string utf8Prefix(const std::string &s, size_t max) {
  if (s.size() <= max) return s;
  size_t n = max;
  while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;
  return s.substr(0, n);
}

} // namespace uitq
