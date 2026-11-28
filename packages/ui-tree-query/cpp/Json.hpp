#pragma once

#include <string>
#include <utility>
#include <vector>

namespace uitq {

struct Json {
  enum class T { Null, Bool, Num, Str, Arr, Obj };

  T t = T::Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<std::pair<std::string, Json>> o;

  static Json parse(const std::string &text);
  static Json number(double v);
  static Json string(std::string v);
  static Json boolean(bool v);
  static Json array();
  static Json object();

  std::string dump() const;
  const Json *get(const std::string &key) const;
  Json &set(const std::string &key, Json value);
  void push(Json value) { a.push_back(std::move(value)); }

  bool isNum() const { return t == T::Num; }
  bool isStr() const { return t == T::Str; }
  bool isObj() const { return t == T::Obj; }
  bool isArr() const { return t == T::Arr; }
};

} // namespace uitq
