// JSI binding of the trace recorder: `global.__uitqTrace`, an object of host functions. Host
// functions are serializable by react-native-worklets, so the same object works inside worklets on
// the UI runtime. Each call converts its arguments and appends one entry; nothing else.
#include "Trace.hpp"
#include "UiTreeQueryCore.h"

#include <jsi/jsi.h>

#include <array>
#include <cstring>
#include <string>

using namespace facebook;
using namespace uitq::trace;

namespace {

// Strings referenced by a Payload until append() copies them.
struct Strings {
  std::array<std::string, Payload::kMax> s;
  int n = 0;
  const std::string *keep(std::string v) {
    if (n >= int(s.size())) return nullptr;
    s[n] = std::move(v);
    return &s[n++];
  }
};

uint32_t key(const char *buf, size_t len) { return intern(buf, len); }

void flatten(jsi::Runtime &rt, const jsi::Value &v, char *prefix, size_t plen, int depth, Payload &p, Strings &strs) {
  if (p.full()) return;
  if (v.isNumber()) { p.num(key(prefix, plen), v.getNumber()); return; }
  if (v.isBool()) { p.boolean(key(prefix, plen), v.getBool()); return; }
  if (v.isNull() || v.isUndefined()) { p.null(key(prefix, plen)); return; }
  if (v.isString()) {
    const std::string *s = strs.keep(v.getString(rt).utf8(rt));
    if (s) p.string(key(prefix, plen), s->data(), s->size());
    return;
  }
  if (!v.isObject() || depth > 3) return;
  jsi::Object o = v.getObject(rt);
  if (o.isFunction(rt) || o.isHostObject(rt)) return;
  auto child = [&](const char *name, size_t nlen, const jsi::Value &cv) {
    size_t len = plen;
    if (plen + nlen + 2 >= 128) return;
    if (plen) prefix[len++] = '.';
    std::memcpy(prefix + len, name, nlen);
    prefix[len + nlen] = 0;
    flatten(rt, cv, prefix, len + nlen, depth + 1, p, strs);
    prefix[plen] = 0;
  };
  if (o.isArray(rt)) {
    jsi::Array a = o.getArray(rt);
    size_t n = std::min<size_t>(a.size(rt), 32);
    for (size_t i = 0; i < n && !p.full(); i++) {
      char idx[12];
      int l = std::snprintf(idx, sizeof idx, "%zu", i);
      child(idx, size_t(l), a.getValueAtIndex(rt, i));
    }
    return;
  }
  jsi::Array names = o.getPropertyNames(rt);
  size_t n = names.size(rt);
  for (size_t i = 0; i < n && !p.full(); i++) {
    jsi::String name = names.getValueAtIndex(rt, i).getString(rt);
    std::string ns = name.utf8(rt);
    child(ns.data(), ns.size(), o.getProperty(rt, jsi::PropNameID::forString(rt, name)));
  }
}

void addPayload(jsi::Runtime &rt, const jsi::Value &v, Payload &p, Strings &strs) {
  char prefix[128];
  if (v.isObject()) {
    prefix[0] = 0;
    flatten(rt, v, prefix, 0, 0, p, strs);
  } else if (!v.isUndefined()) {
    std::memcpy(prefix, "value", 6);
    flatten(rt, v, prefix, 5, 0, p, strs);
  }
}

int handleArg(jsi::Runtime &rt, const jsi::Value &v) {
  if (v.isNumber()) return int(v.getNumber());
  if (!v.isString()) return -1;
  if (!anyRunning()) return -1;
  std::string s = v.getString(rt).utf8(rt);
  return find(s.data(), s.size());
}

uint32_t nameArg(jsi::Runtime &rt, const jsi::Value &v) {
  if (!v.isString()) return intern("?", 1);
  std::string s = v.getString(rt).utf8(rt);
  return intern(s.data(), s.size());
}

// Cold path: options objects for start/watch.
uitq::Json toJson(jsi::Runtime &rt, const jsi::Value &v, int depth = 0) {
  using uitq::Json;
  if (v.isNumber()) return Json::number(v.getNumber());
  if (v.isBool()) return Json::boolean(v.getBool());
  if (v.isString()) return Json::string(v.getString(rt).utf8(rt));
  if (!v.isObject() || depth > 4) return Json();
  jsi::Object o = v.getObject(rt);
  if (o.isArray(rt)) {
    jsi::Array a = o.getArray(rt);
    Json out = Json::array();
    for (size_t i = 0; i < a.size(rt); i++) out.push(toJson(rt, a.getValueAtIndex(rt, i), depth + 1));
    return out;
  }
  if (o.isFunction(rt)) return Json();
  Json out = Json::object();
  jsi::Array names = o.getPropertyNames(rt);
  for (size_t i = 0; i < names.size(rt); i++) {
    std::string k = names.getValueAtIndex(rt, i).getString(rt).utf8(rt);
    out.set(k, toJson(rt, o.getProperty(rt, k.c_str()), depth + 1));
  }
  return out;
}

using Fn = jsi::Value (*)(jsi::Runtime &, const jsi::Value *, size_t);

jsi::Value fStart(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  if (count < 1 || !args[0].isString()) throw jsi::JSError(rt, "trace.start(tag, options?) needs a string tag");
  uitq::Json opts = count > 1 ? toJson(rt, args[1]) : uitq::Json::object();
  if (!opts.isObj()) opts = uitq::Json::object();
  int h = start(args[0].getString(rt).utf8(rt), opts);
  return jsi::Value(double(h));
}

jsi::Value fStop(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  stop(count > 0 && args[0].isString() ? args[0].getString(rt).utf8(rt) : std::string());
  return jsi::Value::undefined();
}

jsi::Value fMark(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  if (count < 2) return jsi::Value::undefined();
  int h = handleArg(rt, args[0]);
  if (h < 0) return jsi::Value::undefined();
  Payload p;
  Strings s;
  if (count > 2) addPayload(rt, args[2], p, s);
  append(h, KMark, nameArg(rt, args[1]), p);
  return jsi::Value::undefined();
}

jsi::Value fLog(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  if (count < 3) return jsi::Value::undefined();
  int h = handleArg(rt, args[0]);
  if (h < 0) return jsi::Value::undefined();
  Payload p;
  if (args[2].isNumber()) {
    // Fast path: one number, no strings, no property enumeration.
    static const uint32_t valueKey = intern("value", 5);
    p.num(valueKey, args[2].getNumber());
    append(h, KLog, nameArg(rt, args[1]), p);
    return jsi::Value::undefined();
  }
  Strings s;
  addPayload(rt, args[2], p, s);
  append(h, KLog, nameArg(rt, args[1]), p);
  return jsi::Value::undefined();
}

// style(tag, id, styleObject) -> styleObject, so a useAnimatedStyle updater can `return trace.style(...)`.
jsi::Value fStyle(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  if (count < 3) return count > 2 ? jsi::Value(rt, args[2]) : jsi::Value::undefined();
  int h = handleArg(rt, args[0]);
  if (h >= 0) {
    Payload p;
    Strings s;
    addPayload(rt, args[2], p, s);
    append(h, KStyle, nameArg(rt, args[1]), p);
  }
  return jsi::Value(rt, args[2]);
}

// interp(label, x, inputRange, outputRange, y, extrapolation, colorSpace?)
jsi::Value fInterp(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  int targets[16];
  int n = interpTargets(targets, 16);
  if (n == 0 || count < 5) return jsi::Value::undefined();  // the common case: nothing is recording
  Payload p;
  Strings s;
  static const uint32_t kx = intern("x", 1), ky = intern("y", 1), kl = intern("extrapolateLeft", 15),
                        kr = intern("extrapolateRight", 16), kc = intern("color", 5), kcs = intern("colorSpace", 10);
  if (args[1].isNumber()) p.num(kx, args[1].getNumber());
  char prefix[128];
  std::memcpy(prefix, "in", 3);
  flatten(rt, args[2], prefix, 2, 0, p, s);
  std::memcpy(prefix, "out", 4);
  flatten(rt, args[3], prefix, 3, 0, p, s);
  bool color = !args[4].isNumber();
  if (args[4].isNumber()) p.num(ky, args[4].getNumber());
  else if (args[4].isString()) {
    if (auto *v = s.keep(args[4].getString(rt).utf8(rt))) p.string(ky, v->data(), v->size());
  }
  p.boolean(kc, color);
  std::string left = "extend", right = "extend";
  if (count > 5) {
    const jsi::Value &e = args[5];
    if (e.isString()) left = right = e.getString(rt).utf8(rt);
    else if (e.isObject()) {
      jsi::Object o = e.getObject(rt);
      jsi::Value l = o.getProperty(rt, "extrapolateLeft"), r = o.getProperty(rt, "extrapolateRight");
      if (l.isString()) left = l.getString(rt).utf8(rt);
      if (r.isString()) right = r.getString(rt).utf8(rt);
    }
  }
  if (auto *v = s.keep(left)) p.string(kl, v->data(), v->size());
  if (auto *v = s.keep(right)) p.string(kr, v->data(), v->size());
  if (count > 6 && args[6].isString()) {
    if (auto *v = s.keep(args[6].getString(rt).utf8(rt))) p.string(kcs, v->data(), v->size());
  }
  uint32_t name = nameArg(rt, args[0]);
  for (int i = 0; i < n; i++) append(targets[i], KInterp, name, p);
  return jsi::Value::undefined();
}

jsi::Value fWatch(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  if (count < 2) return jsi::Value::undefined();
  int h = handleArg(rt, args[0]);
  if (h < 0) return jsi::Value::undefined();
  uitq::Json ids = toJson(rt, args[1]);
  std::vector<std::string> list;
  if (ids.isStr()) list.push_back(ids.s);
  if (ids.isArr()) for (auto &v : ids.a) if (v.isStr()) list.push_back(v.s);
  uint32_t props = 0;
  if (count > 2) {
    uitq::Json pr = toJson(rt, args[2]);
    if (pr.isArr()) {
      for (auto &v : pr.a) {
        if (!v.isStr()) continue;
        if (v.s == "frame") props |= PFrame;
        else if (v.s == "opacity") props |= POpacity;
        else if (v.s == "transform") props |= PTransform;
        else if (v.s == "backgroundColor") props |= PBackground;
        else if (v.s == "radius" || v.s == "borderRadius") props |= PRadius;
        else if (v.s == "shadow" || v.s == "elevation") props |= PShadow;
        else if (v.s == "all") props |= PFrame | POpacity | PTransform | PBackground | PRadius | PShadow;
      }
    }
  }
  watch(h, list, props);
  return jsi::Value::undefined();
}

jsi::Value fActive(jsi::Runtime &, const jsi::Value *, size_t) { return jsi::Value(anyRunning()); }

jsi::Value fHandle(jsi::Runtime &rt, const jsi::Value *args, size_t count) {
  if (count < 1 || !args[0].isString()) return jsi::Value(-1);
  std::string s = args[0].getString(rt).utf8(rt);
  return jsi::Value(find(s.data(), s.size()));
}

void define(jsi::Runtime &rt, jsi::Object &obj, const char *name, unsigned argc, Fn fn) {
  obj.setProperty(rt, name,
                  jsi::Function::createFromHostFunction(rt, jsi::PropNameID::forAscii(rt, name), argc,
                                                        [fn](jsi::Runtime &r, const jsi::Value &, const jsi::Value *a, size_t c) { return fn(r, a, c); }));
}

} // namespace

extern "C" void UiTreeQueryTraceInstall(void *runtime) {
  if (!runtime) return;
  auto &rt = *static_cast<jsi::Runtime *>(runtime);
  setJsThread();
  jsi::Object obj(rt);
  define(rt, obj, "start", 2, fStart);
  define(rt, obj, "stop", 1, fStop);
  define(rt, obj, "mark", 3, fMark);
  define(rt, obj, "log", 3, fLog);
  define(rt, obj, "style", 3, fStyle);
  define(rt, obj, "interp", 7, fInterp);
  define(rt, obj, "watch", 3, fWatch);
  define(rt, obj, "active", 0, fActive);
  define(rt, obj, "handle", 1, fHandle);
  rt.global().setProperty(rt, "__uitqTrace", obj);
}
