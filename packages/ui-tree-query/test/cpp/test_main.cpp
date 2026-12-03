// Unit tests for the shared C++ core: JSON codec and the query/join/fit logic.
#include "ErrorMatch.hpp"
#include "Glob.hpp"
#include "FramesAnalyze.hpp"
#include "Gesture.hpp"
#include "Json.hpp"
#include "Perf.hpp"
#include "PerfSpool.hpp"
#include "PerfWire.hpp"
#include "StartupAnalyze.hpp"
#include "Styles.hpp"
#include "Trace.hpp"
#include "UiTreeQueryCore.h"

#include <algorithm>
#include <stdexcept>
#include <set>
#include <unordered_map>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <initializer_list>
#include <string>
#include <fstream>
#include <unistd.h>
#include <filesystem>
#include <random>
#include <thread>
#include <vector>

using uitq::Json;

namespace {

int checks = 0;
int failures = 0;
std::vector<std::pair<const char *, std::function<void()>>> &tests() {
  static std::vector<std::pair<const char *, std::function<void()>>> t;
  return t;
}
struct Reg {
  Reg(const char *name, std::function<void()> fn) { tests().emplace_back(name, std::move(fn)); }
};

#define CHECK(cond)                                                                   \
  do {                                                                                \
    checks++;                                                                         \
    if (!(cond)) {                                                                    \
      failures++;                                                                     \
      std::fprintf(stderr, "  %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
    }                                                                                 \
  } while (0)
#define CHECK_EQ(a, b) CHECK((a) == (b))
#define TEST(name)                         \
  static void name();                      \
  static Reg reg_##name(#name, name);      \
  static void name()

std::string run(const char *cmd, const std::string &params, const std::string &native, const std::string &react, const char *error = "") {
  char *out = UiTreeQueryBuild(cmd, params.c_str(), native.c_str(), react.c_str(), error);
  std::string s = out ? out : "";
  UiTreeQueryFree(out);
  return s;
}

Json query(const char *cmd, const std::string &params, const std::string &native, const std::string &react) {
  Json j = Json::parse(run(cmd, params, native, react));
  CHECK(j.isObj());
  return j;
}

const Json *find(const Json &list, const char *testID) {
  if (!list.isArr()) return nullptr;
  for (auto &e : list.a) {
    auto id = e.get("testID");
    if (id && id->isStr() && id->s == testID) return &e;
  }
  return nullptr;
}

std::string str(const Json *j) { return j && j->isStr() ? j->s : std::string("<missing>"); }
double num(const Json *j) { return j && j->isNum() ? j->n : -99999; }
const Json *at(const Json *j, std::initializer_list<const char *> path) {
  for (const char *k : path) {
    if (!j) return nullptr;
    j = j->get(k);
  }
  return j;
}

std::string rect(double x, double y, double w, double h) {
  char b[160];
  std::snprintf(b, sizeof b, "{\"x\":%g,\"y\":%g,\"w\":%g,\"h\":%g}", x, y, w, h);
  return b;
}

// A native node with frame == screenFrame and a full visible rect unless overridden.
bool truthyJ(const Json *j) { return j && j->t == Json::T::Bool && j->b; }

std::string nv(int tag, double x, double y, double w, double h, const std::string &extra = "", const std::string &children = "") {
  std::string r = rect(x, y, w, h);
  std::string vis = extra.find("\"visibleRect\"") == std::string::npos ? ",\"visibleRect\":" + r + ",\"screenVisibleRect\":" + r : "";
  return "{\"tag\":" + std::to_string(tag) + ",\"cls\":\"V\",\"frame\":" + r + ",\"screenFrame\":" + r + vis +
         ",\"hidden\":false,\"alpha\":1" + extra + ",\"children\":[" + children + "]}";
}

std::string window(const std::string &children, double w = 400, double h = 800) {
  return "{\"screen\":{\"w\":" + std::to_string(w) + ",\"h\":" + std::to_string(h) + "},\"windows\":[" +
         nv(1, 0, 0, w, h, "", children) + "]}";
}

std::string fiber(int parent, int kind, const char *type, int tag, const std::string &props, const std::string &rectJson = "null", const std::string &extra = "") {
  return "{\"parent\":" + std::to_string(parent) + ",\"kind\":" + std::to_string(kind) + ",\"type\":" +
         (type ? std::string("\"") + type + "\"" : "null") + ",\"tag\":" + (tag ? std::to_string(tag) : "null") +
         ",\"props\":" + props + ",\"rect\":" + rectJson + ",\"box\":" + rectJson + extra + "}";
}

std::string react(std::initializer_list<std::string> fibers) {
  std::string s = "{\"error\":null,\"nodes\":[";
  bool first = true;
  for (auto &f : fibers) {
    if (!first) s += ",";
    s += f;
    first = false;
  }
  return s + "]}";
}

std::string arr4(double x, double y, double w, double h) {
  char b[120];
  std::snprintf(b, sizeof b, "[%g,%g,%g,%g]", x, y, w, h);
  return b;
}

// ---------------------------------------------------------------------------------------------
// JSON codec

TEST(json_parses_values) {
  Json j = Json::parse(R"( {"a":[1,-2.5,3e2,true,false,null,"x"],"b":{"c":{}}} )");
  CHECK(j.isObj());
  auto a = j.get("a");
  CHECK(a && a->isArr() && a->a.size() == 7);
  CHECK_EQ(a->a[1].n, -2.5);
  CHECK_EQ(a->a[2].n, 300);
  CHECK(a->a[3].t == Json::T::Bool && a->a[3].b);
  CHECK(a->a[5].t == Json::T::Null);
  CHECK_EQ(a->a[6].s, "x");
  CHECK(at(&j, {"b", "c"}) && at(&j, {"b", "c"})->isObj());
}

TEST(json_decodes_escapes_and_unicode) {
  CHECK_EQ(Json::parse(R"("a\"b\\c\/d\n\t\r\b\f")").s, std::string("a\"b\\c/d\n\t\r\b\f"));
  CHECK_EQ(Json::parse(R"("\u00e9")").s, "\xC3\xA9");
  CHECK_EQ(Json::parse(R"("\ud83d\ude00")").s, "\xF0\x9F\x98\x80");
  CHECK_EQ(Json::parse(R"("\ud83d")").s, "\xEF\xBF\xBD");
  CHECK_EQ(Json::parse(R"("\ude00x")").s, "\xEF\xBF\xBDx");
  CHECK_EQ(Json::parse(R"("\ud83d\u0041")").s, "\xEF\xBF\xBD" "A");
}

TEST(json_rejects_invalid_input) {
  for (const char *bad : {"", " ", "nan", "NaN", "inf", "-inf", "Infinity", "0x10", "01", "1.", ".5", "1e", "1e+", "-", "+1",
                          "[1,]", "[1 2]", "{\"a\"}", "{\"a\":}", "{a:1}", "\"abc", "\"\\x\"", "\"\\u12G4\"", "\"\\u12\"",
                          "1 2", "tru", "nul", "[", "]", "{\"a\":1,}", "\"\\", "[1]x"}) {
    Json j = Json::parse(bad);
    if (j.t != Json::T::Null) std::fprintf(stderr, "  accepted invalid input: %s\n", bad);
    CHECK(j.t == Json::T::Null);
  }
}

TEST(json_clamps_out_of_range_numbers) {
  Json big = Json::parse("-2.2222e2222253");
  CHECK(big.isNum() && big.n == -std::numeric_limits<double>::max());
  CHECK_EQ(Json::parse(big.dump()).dump(), big.dump());
  CHECK_EQ(std::strtod(big.dump().c_str(), nullptr), -std::numeric_limits<double>::max());
  CHECK_EQ(Json::number(0.1).dump(), "0.1");
  CHECK_EQ(Json::number(1.0 / 3).dump(), "0.33333333333333331");
  CHECK_EQ(Json::parse("1e-400").n, 0);
}

TEST(json_limits_nesting_depth) {
  std::string deep(5000, '[');
  deep += std::string(5000, ']');
  CHECK(Json::parse(deep).t == Json::T::Null);
  std::string ok(1000, '[');
  ok += std::string(1000, ']');
  CHECK(Json::parse(ok).isArr());
}

TEST(json_duplicate_keys_use_last_value) {
  Json j = Json::parse(R"({"a":1,"b":2,"a":3})");
  CHECK_EQ(num(j.get("a")), 3);
  j.set("a", Json::number(4));
  CHECK_EQ(num(j.get("a")), 4);
}

TEST(json_dumps_and_round_trips) {
  Json o = Json::object();
  o.set("s", Json::string(std::string("q\"\\\n\x01", 5)));
  o.set("i", Json::number(42));
  o.set("f", Json::number(0.1));
  o.set("nan", Json::number(NAN));
  o.set("inf", Json::number(INFINITY));
  o.set("big", Json::number(1e300));
  std::string d = o.dump();
  CHECK_EQ(d, R"({"s":"q\"\\\n\u0001","i":42,"f":0.1,"nan":null,"inf":null,"big":1e+300})");
  CHECK_EQ(Json::parse(d).dump(), d);
  o.set("i", Json::number(7));
  CHECK_EQ(num(o.get("i")), 7);
  CHECK_EQ(o.o.size(), 6u);
}

TEST(json_numbers_ignore_c_locale) {
  const char *saved = std::setlocale(LC_NUMERIC, nullptr);
  std::string restore = saved ? saved : "C";
  bool switched = false;
  for (const char *loc : {"de_DE.UTF-8", "de_DE", "fr_FR.UTF-8", "ru_RU.UTF-8"}) {
    if (std::setlocale(LC_NUMERIC, loc)) {
      switched = true;
      break;
    }
  }
  CHECK_EQ(Json::parse("1.5").n, 1.5);
  CHECK_EQ(Json::number(2.25).dump(), "2.25");
  std::setlocale(LC_NUMERIC, restore.c_str());
  if (!switched) std::fprintf(stderr, "  (no comma-decimal locale installed; ran in C locale)\n");
}

// ---------------------------------------------------------------------------------------------
// Query

TEST(query_survives_garbage_and_missing_inputs) {
  for (const char *cmd : {"measure", "tree", "fits", "squeezed", "", "bogus"}) {
    for (const char *in : {"", "null", "[]", "{}", "42", "\"x\"", "{\"nodes\":7}", "{\"windows\":{}}", "not json"}) {
      Json j = query(cmd, in, in, in);
      CHECK(j.isObj());
    }
  }
  char *out = UiTreeQueryBuild(nullptr, nullptr, nullptr, nullptr, nullptr);
  CHECK(out && Json::parse(out).isObj());
  UiTreeQueryFree(out);
  UiTreeQueryFree(nullptr);
}

TEST(query_reports_status_for_each_case) {
  std::string native = window(
      nv(10, 10, 10, 50, 50) + "," +
      nv(11, 10, 70, 200, 40, ",\"visibleRect\":" + rect(10, 70, 100, 40)) + "," +
      nv(12, 10, 120, 50, 50, ",\"alpha\":0,\"visibleRect\":null") + "," +
      nv(13, -500, 0, 50, 50, ",\"visibleRect\":null"));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null", "null", ",\"rootTag\":1"),
      fiber(0, 5, "RCTView", 10, R"({"testID":"vis"})", arr4(10, 10, 50, 50)),
      fiber(0, 5, "RCTView", 11, R"({"testID":"clip"})", arr4(10, 70, 200, 40)),
      fiber(0, 5, "RCTView", 12, R"({"testID":"hid"})", arr4(10, 120, 50, 50)),
      fiber(0, 5, "RCTView", 13, R"({"testID":"off"})", arr4(-500, 0, 50, 50)),
      fiber(0, 5, "RCTView", 14, R"({"testID":"flat"})", arr4(1, 1, 1, 1)),
      fiber(0, 5, "RCTView", 0, R"({"testID":"untagged"})", arr4(1, 1, 1, 1)),
      fiber(0, 5, "RCTText", 10, R"({"testID":"outer"})", arr4(10, 10, 50, 50)),
      fiber(7, 5, "RCTVirtualText", 15, R"({"testID":"span"})", arr4(10, 10, 20, 20)),
  });
  Json j = query("measure", R"({"visibleOnly":false})", native, r);
  auto joined = j.get("joined");
  CHECK_EQ(str(at(find(*joined, "vis"), {"status"})), "visible");
  CHECK_EQ(str(at(find(*joined, "clip"), {"status"})), "clipped");
  CHECK_EQ(str(at(find(*joined, "hid"), {"status"})), "hidden");
  CHECK_EQ(str(at(find(*joined, "off"), {"status"})), "offscreen");
  // A View with a test id always forms a native view (Fabric's rule): without one it is still mounting.
  CHECK_EQ(str(at(find(*joined, "flat"), {"status"})), "not-mounted");
  // Text inside Text is drawn by its paragraph: flattened.
  CHECK_EQ(str(at(find(*joined, "span"), {"status"})), "flattened");
  CHECK_EQ(str(at(find(*joined, "untagged"), {"status"})), "not-mounted");

  Json visible = query("measure", "{}", native, r);
  CHECK(find(*visible.get("joined"), "vis") && find(*visible.get("joined"), "clip"));
  CHECK(!find(*visible.get("joined"), "hid") && !find(*visible.get("joined"), "off") && !find(*visible.get("joined"), "flat"));
}

TEST(query_owners_and_text_only_on_text_nodes) {
  std::string native = window(nv(20, 0, 0, 100, 100) + "," + nv(21, 0, 0, 100, 20));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 0, "App", 0, "{}"),
      fiber(1, 0, "Card", 0, "{}"),
      fiber(2, 5, "RCTView", 20, R"({"testID":"box"})", arr4(0, 0, 100, 100)),
      fiber(3, 11, "Text", 0, "{}"),
      fiber(4, 5, "RCTText", 21, R"({"testID":"label"})", arr4(0, 0, 100, 20)),
      fiber(5, 6, nullptr, 0, "null", "null", ",\"text\":\"Hello \""),
      fiber(5, 5, "RCTVirtualText", 0, "{}"),
      fiber(7, 6, nullptr, 0, "null", "null", ",\"text\":\"world\""),
  });
  Json j = query("measure", R"({"visibleOnly":false})", native, r);
  auto joined = j.get("joined");
  const Json *box = find(*joined, "box");
  const Json *label = find(*joined, "label");
  CHECK(box && !box->get("text"));
  CHECK_EQ(str(at(label, {"text"})), "Hello world");
  auto owners = at(box, {"owners"});
  CHECK(owners && owners->isArr() && owners->a.size() == 2 && owners->a[0].s == "App" && owners->a[1].s == "Card");
  CHECK_EQ(str(&at(label, {"owners"})->a[0]), "Text");
}

TEST(query_places_react_layout_through_root_view) {
  std::string native = window(nv(5, 0, 50, 400, 750, ",\"screenFrame\":" + rect(0, 70, 400, 750), nv(30, 20, 160, 100, 40)));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null", "null", ",\"rootTag\":5"),
      fiber(0, 5, "RCTView", 30, R"({"testID":"a"})", arr4(20, 110, 100, 40)),
  });
  Json j = query("measure", "{}", native, r);
  const Json *a = find(*j.get("joined"), "a");
  CHECK_EQ(num(at(a, {"react", "layout", "y"})), 160);
  CHECK_EQ(num(at(a, {"react", "screenLayout", "y"})), 180);
  CHECK_EQ(num(at(a, {"delta", "y"})), 0);
  CHECK(at(a, {"mismatch"}) && !at(a, {"mismatch"})->b);
}

TEST(query_box_is_placed_at_scrolled_position) {
  std::string scrollOff = ",\"scrollOffset\":{\"x\":0,\"y\":30}";
  std::string native = window(
      nv(40, 0, 0, 400, 800, ",\"scroll\":true,\"contentOffset\":{\"x\":0,\"y\":30}",
         nv(41, 0, -30, 400, 2000, scrollOff, nv(42, 10, 70, 50, 50, scrollOff))));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTScrollView", 40, "{}", arr4(0, 0, 400, 800)),
      fiber(1, 5, "RCTScrollContentView", 41, "{}", arr4(0, -30, 400, 2000)),
      fiber(2, 5, "RCTView", 42, R"({"testID":"item"})", "[10,70,50,50]", ""),
      fiber(2, 5, "RCTView", 43, R"({"testID":"flat"})", "[10,130,50,50]", ""),
  });
  // Fabric's untransformed box ignores scroll: report it 30 lower than the real position.
  std::string fixed = r;
  for (auto [from, to] : {std::pair<std::string, std::string>{"\"box\":[10,70,50,50]", "\"box\":[10,100,50,50]"},
                          {"\"box\":[10,130,50,50]", "\"box\":[10,160,50,50]"},
                          {"\"box\":[0,-30,400,2000]", "\"box\":[0,0,400,2000]"}}) {
    auto p = fixed.find(from);
    CHECK(p != std::string::npos);
    if (p != std::string::npos) fixed.replace(p, from.size(), to);
  }
  Json j = query("measure", R"({"visibleOnly":false})", native, fixed);
  CHECK_EQ(num(at(find(*j.get("joined"), "item"), {"react", "box", "y"})), 70);
  CHECK_EQ(num(at(find(*j.get("joined"), "flat"), {"react", "box", "y"})), 130);
}

TEST(query_fit_verdicts) {
  std::string tm = [](const char *natural, const char *wrapped, int lines, bool truncated, const char *ellipsized) {
    return std::string(",\"textMetrics\":{\"natural\":") + natural + ",\"wrapped\":" + wrapped + ",\"lines\":" + std::to_string(lines) +
           ",\"renderedLines\":1,\"truncated\":" + (truncated ? "true" : "false") + ellipsized + "}";
  }("{\"w\":400,\"h\":20}", "{\"w\":118,\"h\":80}", 4, true, ",\"ellipsized\":true");
  std::string tmNoNative = ",\"textMetrics\":{\"natural\":{\"w\":400,\"h\":20},\"wrapped\":{\"w\":118,\"h\":80},\"lines\":4,\"truncated\":true}";
  std::string tmWrap = ",\"textMetrics\":{\"natural\":{\"w\":300,\"h\":20},\"wrapped\":{\"w\":150,\"h\":60},\"lines\":3,\"truncated\":false}";
  std::string native = window(
      nv(50, 20, 10, 120, 20, tm) + "," +
      nv(51, 20, 40, 120, 20, tmNoNative) + "," +
      nv(52, 20, 70, 120, 20, tmNoNative) + "," +
      nv(53, 20, 100, 160, 60, tmWrap) + "," +
      nv(54, 20, 170, 95, 30) + "," +
      nv(55, 20, 210, 100, 40, ",\"clips\":false") + "," + nv(56, 20, 210, 160, 20) + "," +
      nv(57, 20, 260, 100, 40, ",\"clips\":true") + "," + nv(58, 20, 260, 160, 20, ",\"visibleRect\":" + rect(20, 260, 100, 20)) + "," +
      nv(59, 300, 320, 200, 30, ",\"visibleRect\":" + rect(300, 320, 100, 30)) + "," +
      nv(60, 900, 320, 50, 30, ",\"visibleRect\":null") + "," +
      nv(61, 0, 360, 400, 100, ",\"scroll\":true") + "," + nv(62, 0, 360, 400, 900, ",\"visibleRect\":" + rect(0, 360, 400, 100)) + "," +
      nv(63, 20, 470, 95, 40) + "," + nv(64, 20, 470, 160, 20));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTText", 50, R"({"testID":"cut-native"})", arr4(20, 10, 120, 20)),
      fiber(0, 5, "RCTText", 51, R"({"testID":"cut-lines","numberOfLines":1})", arr4(20, 40, 120, 20)),
      fiber(0, 5, "RCTText", 52, R"({"testID":"cut-clip","numberOfLines":1,"ellipsizeMode":"clip"})", arr4(20, 70, 120, 20)),
      fiber(0, 5, "RCTText", 53, R"({"testID":"wrap"})", arr4(20, 100, 160, 60)),
      fiber(0, 5, "RCTView", 54, R"({"testID":"shrunk","style":[{"width":150},[{"height":30}]]})", arr4(20, 170, 95, 30)),
      fiber(0, 5, "RCTView", 55, R"({"testID":"spill"})", arr4(20, 210, 100, 40)),
      fiber(6, 5, "RCTView", 56, "{}", arr4(20, 210, 160, 20)),
      fiber(0, 5, "RCTView", 57, R"({"testID":"clipper","style":{"overflow":"hidden"}})", arr4(20, 260, 100, 40)),
      fiber(8, 5, "RCTView", 58, "{}", arr4(20, 260, 160, 20)),
      fiber(0, 5, "RCTView", 59, R"({"testID":"edge"})", arr4(300, 320, 200, 30)),
      fiber(0, 5, "RCTView", 60, R"({"testID":"gone"})", arr4(900, 320, 50, 30)),
      fiber(0, 5, "RCTScrollView", 61, R"({"testID":"scroller"})", arr4(0, 360, 400, 100)),
      fiber(12, 5, "RCTScrollContentView", 62, "{}", arr4(0, 360, 400, 900)),
      fiber(0, 5, "RCTView", 63, R"({"testID":"both","style":{"width":150}})", arr4(20, 470, 95, 40)),
      fiber(14, 5, "RCTView", 64, "{}", arr4(20, 470, 160, 20)),
  });
  Json j = query("fits", R"({"visibleOnly":false})", native, r);
  auto nodes = j.get("nodes");
  CHECK(nodes && nodes->isArr());
  auto verdict = [&](const char *id) { return str(at(find(*nodes, id), {"verdict"})); };
  auto firstIssue = [&](const char *id) -> const Json * {
    auto issues = at(find(*nodes, id), {"issues"});
    return issues && issues->isArr() && !issues->a.empty() ? &issues->a[0] : nullptr;
  };
  CHECK_EQ(verdict("cut-native"), "truncated");
  CHECK_EQ(str(at(firstIssue("cut-native"), {"ellipsisSource"})), "native-layout");
  CHECK_EQ(num(at(firstIssue("cut-native"), {"needsWidth"})), 400);  // one rendered line: the width it needs
  CHECK_EQ(num(at(firstIssue("cut-native"), {"hasWidth"})), 120);
  CHECK(at(firstIssue("cut-native"), {"ellipsized"})->b);
  CHECK_EQ(str(at(firstIssue("cut-lines"), {"ellipsisSource"})), "rn-rule");
  CHECK(at(firstIssue("cut-lines"), {"ellipsized"})->b);
  CHECK_EQ(str(at(firstIssue("cut-lines"), {"ellipsizeMode"})), "tail");
  CHECK(!at(firstIssue("cut-clip"), {"ellipsized"})->b);
  CHECK_EQ(verdict("wrap"), "wraps");
  CHECK_EQ(verdict("shrunk"), "squeezed");
  CHECK_EQ(num(at(firstIssue("shrunk"), {"declared"})), 150);
  CHECK_EQ(verdict("spill"), "overflowing");
  CHECK_EQ(num(at(firstIssue("spill"), {"by", "right"})), 60);
  CHECK_EQ(verdict("clipper"), "clipping-content");
  CHECK_EQ(verdict("edge"), "exceeds-screen");
  CHECK_EQ(verdict("gone"), "fits");
  CHECK_EQ(verdict("scroller"), "fits");
  CHECK_EQ(verdict("both"), "squeezed");
  auto bothIssues = at(find(*nodes, "both"), {"issues"});
  CHECK(bothIssues && bothIssues->a.size() == 2);

  Json sq = query("squeezed", R"({"visibleOnly":false})", native, r);
  CHECK(!find(*sq.get("nodes"), "wrap") && !find(*sq.get("nodes"), "gone") && find(*sq.get("nodes"), "shrunk"));
}

TEST(a_modal_backdrop_whose_card_takes_the_middle_takes_the_touches) {
  // finance-sample's transparent Modal (iOS): md-backdrop (40, 30 % ink) over the screen, md-card (41)
  // in its middle. Natively the card is not inside the backdrop (Fabric need not nest native views as
  // React does); in React's tree it is: a touch at the middle stays in the Modal.
  std::string native = window(nv(10, 0, 0, 400, 800, R"(,"order":2,"backgroundColor":"#FFFFFFFF")") + "," +
                              nv(40, 0, 0, 400, 800, R"(,"order":8,"backgroundColor":"#0000004D")") + "," +
                              nv(41, 80, 330, 240, 140, R"(,"order":9,"backgroundColor":"#FFFFFFFF")"));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"content"})", arr4(0, 0, 400, 800)),
                         fiber(0, 5, "RCTView", 40, R"({"testID":"md-backdrop"})", arr4(0, 0, 400, 800)),
                         fiber(2, 5, "RCTView", 41, R"({"testID":"md-card"})", arr4(80, 330, 240, 140))});
  Json c = query("covered", R"({"min":0})", native, r);
  const Json *ov = nullptr;
  for (auto &o : c.get("overlays")->a) if (str(o.get("testID")) == "md-backdrop") ov = &o;
  CHECK(ov && ov->get("blocksTouches")->b);
}

TEST(a_rounded_clip_cuts_what_shows_of_a_child) {
  // finance-sample's vs-round: 100x100, borderRadius 50, overflow hidden; vs-corner (20x20) in its
  // top-left corner: 13.7 % of it is drawn, and nothing at its centre.
  std::string native = window(nv(10, 100, 200, 100, 100, R"(,"order":2,"clips":true,"backgroundColor":"#3B5BFDFF","style":{"radii":{"topLeft":50,"topRight":50,"bottomRight":50,"bottomLeft":50}})",
                                 nv(11, 100, 200, 20, 20, R"(,"order":3,"backgroundColor":"#FF8800FF")")));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"vs-round"})", arr4(100, 200, 100, 100)),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"vs-corner"})", arr4(100, 200, 20, 20))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  const Json *corner = find(*m.get("joined"), "vs-corner");
  CHECK_EQ(str(at(corner, {"status"})), "clipped");
  CHECK(num(at(corner, {"drawnShare"})) > 0.1 && num(at(corner, {"drawnShare"})) < 0.18);
  CHECK_EQ(str(at(find(*m.get("joined"), "vs-round"), {"status"})), "visible");
  // A child that fills its round container (an avatar's image) takes the circle as its shape: not clipped.
  std::string avatar = window(nv(20, 10, 10, 40, 40, R"(,"order":2,"clips":true,"style":{"radii":{"topLeft":20,"topRight":20,"bottomRight":20,"bottomLeft":20}})",
                                 nv(21, 10, 10, 40, 40, R"(,"order":3,"contents":true)")));
  std::string ar = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 20, R"({"testID":"avatar"})", arr4(10, 10, 40, 40)),
                          fiber(1, 5, "RCTImageView", 21, R"({"testID":"avatar-img"})", arr4(10, 10, 40, 40))});
  CHECK_EQ(str(at(find(*query("measure", R"({"visibleOnly":false})", avatar, ar).get("joined"), "avatar-img"), {"status"})), "visible");
  // At its centre only the round container is drawn.
  Json l = query("layers", R"({"at":{"x":110,"y":210}})", native, r);
  for (auto &v : l.get("stack")->a) CHECK(str(v.get("testID")) != "vs-corner");
  // Near the curve, inside it, the corner shows.
  Json l2 = query("layers", R"({"at":{"x":118,"y":218}})", native, r);
  CHECK_EQ(str(at(&l2.get("stack")->a.at(0), {"testID"})), "vs-corner");
}

TEST(styles_flag_declared_effects_the_platform_never_draws) {
  // finance-sample's vs-blur (filter blur 6: drawn sharp on iOS) and vs-shadow (shadow* props: nothing
  // on Android). Each is "declared, not drawn" on that platform only.
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"vs-blur","style":{"width":80,"height":40,"filter":[{"blur":6}]}})", arr4(0, 0, 80, 40)),
                         fiber(0, 5, "RCTView", 11, R"({"testID":"vs-shadow","style":{"width":80,"height":40,"shadowColor":"#000","shadowOpacity":0.3,"shadowRadius":6}})", arr4(0, 50, 80, 40))});
  auto diffsOf = [&](const char *platform, const char *id) {
    std::string native = window(nv(10, 0, 0, 80, 40) + "," + nv(11, 0, 50, 80, 40));
    native.insert(1, std::string("\"platform\":\"") + platform + "\",");
    Json st = query("styles", R"({"visibleOnly":false})", native, r);
    std::string props;
    for (auto &d : at(find(*st.get("nodes"), id), {"diffs"})->a) props += str(d.get("prop")) + " ";
    return props;
  };
  CHECK(diffsOf("ios", "vs-blur").find("filter") != std::string::npos);
  {  // the CSS string form, with an iOS filter beside it
    std::string rs = react({fiber(-1, 3, nullptr, 0, "null"),
                            fiber(0, 5, "RCTView", 10, R"J({"testID":"css","style":{"filter":"brightness(1.2) blur(6px)"}})J", arr4(0, 0, 80, 40)),
                            fiber(0, 5, "RCTView", 11, R"J({"testID":"bright","style":{"filter":"brightness(1.2)"}})J", arr4(0, 50, 80, 40))});
    std::string native = window(nv(10, 0, 0, 80, 40) + "," + nv(11, 0, 50, 80, 40));
    native.insert(1, "\"platform\":\"ios\",");
    Json st = query("styles", R"({"visibleOnly":false})", native, rs);
    CHECK(at(find(*st.get("nodes"), "css"), {"diffs"})->a.size() == 1);
    CHECK(at(find(*st.get("nodes"), "bright"), {"diffs"})->a.empty());
  }
  CHECK(diffsOf("android", "vs-blur").find("filter") == std::string::npos);
  CHECK(diffsOf("android", "vs-shadow").find("shadow.color") != std::string::npos);  // one per printed line
  CHECK(diffsOf("android", "vs-shadow").find("shadow.radius") != std::string::npos);
  {  // the reason travels with each diff (the CLI prints it in the native column)
    std::string native = window(nv(10, 0, 0, 80, 40) + "," + nv(11, 0, 50, 80, 40));
    native.insert(1, "\"platform\":\"android\",");
    Json st = query("styles", R"({"visibleOnly":false})", native, r);
    const Json *d = at(find(*st.get("nodes"), "vs-shadow"), {"diffs"});
    CHECK(d && !d->a.empty() && str(d->a[0].get("native")).rfind("not drawn on Android", 0) == 0);
  }
  CHECK(diffsOf("ios", "vs-shadow").find("shadow") == std::string::npos);
}

TEST(android_touches_go_by_zindex_order_not_elevation) {
  // finance-sample's z screen (Android): z-a (elevation 8) comes first, z-b after it; they overlap.
  // Drawn: z-a over z-b (elevation). Touched: z-b (React Native's hit test goes by child order and
  // zIndex). The snapshot lists children in drawing order with each one's touch index ("ti").
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string native = window(nv(10, 0, 0, 400, 300, R"(,"order":2)",
                                 nv(12, 80, 50, 120, 100, R"(,"order":3,"ti":1,"backgroundColor":"#00FF00FF")") + "," +
                                 nv(11, 20, 20, 120, 80, R"(,"order":4,"ti":0,"z":8,"backgroundColor":"#FF0000FF")")));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"z-root"})", arr4(0, 0, 400, 300)),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"z-a","style":{"elevation":8}})", arr4(20, 20, 120, 80), press),
                         fiber(1, 5, "RCTView", 12, R"({"testID":"z-b"})", arr4(80, 50, 120, 100), press)});
  Json l = query("layers", R"({"at":{"x":110,"y":75}})", native, r);
  CHECK_EQ(str(at(&l.get("stack")->a.at(0), {"testID"})), "z-a");  // drawn on top
  CHECK_EQ(str(at(&l, {"touch", "receiver", "testID"})), "z-b");     // but z-b takes the touch
  // Without touch indexes (iOS), the touch follows paint order.
  std::string ios = window(nv(10, 0, 0, 400, 300, R"(,"order":2)",
                              nv(11, 20, 20, 120, 80, R"(,"order":3,"backgroundColor":"#FF0000FF")") + "," +
                              nv(12, 80, 50, 120, 100, R"(,"order":4,"backgroundColor":"#00FF00FF")")));
  Json li = query("layers", R"({"at":{"x":110,"y":75}})", ios, r);
  CHECK_EQ(str(at(&li, {"touch", "receiver", "testID"})), "z-b");
}

TEST(lines_lower_than_their_letters_cut_the_letters) {
  // finance-sample's tf-tight: fontSize 24, lineHeight 12: the tops of the letters are cut off.
  std::string tm = R"J(,"textMetrics":{"natural":{"w":157,"h":12},"wrapped":{"w":157,"h":12},"lines":1,"renderedLines":1,"truncated":false})J";
  std::string native = window(nv(10, 0, 0, 200, 12, tm) + "," + nv(11, 0, 40, 200, 29, tm));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTText", 10, R"({"testID":"tf-tight","style":{"fontSize":24,"lineHeight":12}})", arr4(0, 0, 200, 12)),
                         fiber(0, 5, "RCTText", 11, R"({"testID":"tf-normal","style":{"fontSize":24,"lineHeight":24}})", arr4(0, 40, 200, 29))});
  Json f = query("fits", R"({"visibleOnly":false})", native, r);
  CHECK_EQ(str(at(find(*f.get("nodes"), "tf-tight"), {"verdict"})), "letters-cut");
  CHECK_EQ(str(at(find(*f.get("nodes"), "tf-normal"), {"verdict"})), "fits");  // lineHeight = fontSize is common and fine
}

TEST(review_fixes_round_avatar_coverage_slop_clip_and_disabled_ancestors) {
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  {  // An avatar's image (filling its round container) under an opaque sheet is covered, not 78 %.
    std::string native = window(nv(20, 10, 10, 40, 40, R"(,"order":2,"clips":true,"style":{"radii":{"topLeft":20,"topRight":20,"bottomRight":20,"bottomLeft":20}})",
                                   nv(21, 10, 10, 40, 40, R"(,"order":3,"contents":true)")) + "," +
                                nv(30, 0, 0, 400, 800, R"(,"order":9,"backgroundColor":"#FFFFFFFF")"));
    std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 20, R"({"testID":"avatar"})", arr4(10, 10, 40, 40)),
                           fiber(1, 5, "RCTImageView", 21, R"({"testID":"avatar-img"})", arr4(10, 10, 40, 40)),
                           fiber(0, 5, "RCTView", 30, R"({"testID":"sheet"})", arr4(0, 0, 400, 800))});
    Json m = query("measure", R"({"visibleOnly":false})", native, r);
    CHECK_EQ(str(at(find(*m.get("joined"), "avatar-img"), {"status"})), "covered");
  }
  {  // hitSlop does not reach past the scroll view that clips the row: a touch above it is the header's.
    std::string native = window(nv(40, 0, 0, 400, 60, R"(,"order":2,"backgroundColor":"#EEEEEEFF")") + "," +
                                nv(50, 0, 60, 400, 700, R"(,"order":3,"clips":true)", nv(51, 0, 60, 400, 44, R"(,"order":4)")));
    std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 40, R"({"testID":"header"})", arr4(0, 0, 400, 60), press),
                           fiber(0, 5, "RCTScrollView", 50, R"({"testID":"list"})", arr4(0, 60, 400, 700)),
                           fiber(2, 5, "RCTView", 51, R"({"testID":"row","hitSlop":20})", arr4(0, 60, 400, 44), press)});
    Json l = query("layers", R"({"at":{"x":200,"y":50}})", native, r);
    CHECK_EQ(str(at(&l, {"touch", "receiver", "testID"})), "header");
  }
  {  // iOS: a container with user interaction off (mid-transition) takes its subviews out of touches.
    std::string native = window(nv(60, 0, 0, 400, 800, R"(,"order":2,"touch":false)", nv(61, 100, 100, 100, 44, R"(,"order":3,"backgroundColor":"#3B5BFDFF")")));
    std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 61, R"({"testID":"next"})", arr4(100, 100, 100, 44), press)});
    Json l = query("layers", R"({"at":{"x":150,"y":120}})", native, r);
    CHECK(at(&l, {"touch", "receiver"}) == nullptr);
  }
}

TEST(a_transparent_scrim_that_takes_the_touches_is_an_overlay_and_a_redbox_is_named) {
  // finance-sample's ModalBottomSheet: a transparent full-screen host over the list takes every touch.
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string rows = nv(11, 0, 300, 400, 44, R"(,"order":3,"backgroundColor":"#FFFFFFFF")") + "," + nv(12, 0, 400, 400, 44, R"(,"order":4,"backgroundColor":"#FFFFFFFF")");
  std::string native = window(nv(10, 0, 0, 400, 800, R"(,"order":2,"backgroundColor":"#F4F5F7FF")", rows) + "," +
                              nv(20, 0, 0, 400, 800, R"(,"order":9)", nv(21, 0, 600, 400, 200, R"(,"order":10,"backgroundColor":"#FFFFFFFF")")));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"list"})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"sh-bg-row-2"})", arr4(0, 300, 400, 44), press),
                         fiber(1, 5, "RCTView", 12, R"({"testID":"sh-bg-row-3"})", arr4(0, 400, 400, 44), press),
                         fiber(0, 5, "BottomSheetView", 20, R"({"testID":"sm-host"})", arr4(0, 0, 400, 800), press),
                         fiber(4, 5, "RCTView", 21, R"({"testID":"sm-content"})", arr4(0, 600, 400, 200))});
  Json c = query("covered", R"({"min":0})", native, r);
  const Json *ov = nullptr;
  for (auto &o : c.get("overlays")->a) if (str(o.get("testID")) == "sm-host") ov = &o;
  CHECK(ov && truthyJ(ov->get("transparent")) && truthyJ(ov->get("blocksTouches")));
  {  // Android: the scrim is the library's host, box-none to React, intercepting touches natively.
    std::string host = window(nv(10, 0, 0, 400, 800, R"(,"order":2,"backgroundColor":"#F4F5F7FF")", rows) + "," +
                              nv(20, 0, 0, 400, 800, R"J(,"order":9,"gestures":[{"kind":"intercept","tag":0,"enabled":true,"continuous":true}])J",
                                 nv(21, 0, 600, 400, 200, R"(,"order":10,"backgroundColor":"#FFFFFFFF")")));
    std::string rb = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"list"})", arr4(0, 0, 400, 800)),
                            fiber(1, 5, "RCTView", 11, R"({"testID":"sh-bg-row-2"})", arr4(0, 300, 400, 44), press),
                            fiber(1, 5, "RCTView", 12, R"({"testID":"sh-bg-row-3"})", arr4(0, 400, 400, 44), press),
                            fiber(0, 5, "BottomSheetView", 20, R"({"testID":"sm-host","pointerEvents":"box-none"})", arr4(0, 0, 400, 800)),
                            fiber(4, 5, "RCTView", 21, R"({"testID":"sm-content"})", arr4(0, 600, 400, 200))});
    Json ch = query("covered", R"({"min":0})", host, rb);
    bool found = false;
    for (auto &o : ch.get("overlays")->a) found = found || (str(o.get("testID")) == "sm-host" && truthyJ(o.get("transparent")));
    CHECK(found);
  }
  {  // iOS: UIKit's own hit test at the middle returns the library's host (box-none to React).
    // As on the device: the host spans the app's body (0,111 390x699 of a 390x844 screen: 83 %).
    std::string host = window(nv(10, 0, 0, 400, 800, R"(,"order":2,"backgroundColor":"#F4F5F7FF")", rows) + "," +
                              nv(20, 0, 105, 400, 663, R"(,"order":9,"nativeHit":true)", nv(21, 0, 600, 400, 168, R"(,"order":10,"backgroundColor":"#FFFFFFFF")")));
    std::string rb = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"list"})", arr4(0, 0, 400, 800)),
                            fiber(1, 5, "RCTView", 11, R"({"testID":"sh-bg-row-2"})", arr4(0, 300, 400, 44), press),
                            fiber(1, 5, "RCTView", 12, R"({"testID":"sh-bg-row-3"})", arr4(0, 400, 400, 44), press),
                            fiber(0, 5, "BottomSheetView", 20, R"({"testID":"sm-host","pointerEvents":"box-none"})", arr4(0, 0, 400, 800)),
                            fiber(4, 5, "RCTView", 21, R"({"testID":"sm-content"})", arr4(0, 600, 400, 200))});
    Json ch = query("covered", R"({"min":0})", host, rb);
    bool found = false;
    for (auto &o : ch.get("overlays")->a) found = found || (str(o.get("testID")) == "sm-host" && truthyJ(o.get("transparent")));
    CHECK(found);
  }
  {  // measure carries a library modal's flag (back treats it like a Modal: Back closes it).
    std::string rm = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "BottomSheetView", 20, R"({"testID":"add-money-sheet","modal":true})", arr4(0, 0, 400, 800))});
    Json mm = query("measure", R"({"visibleOnly":false})", window(nv(20, 0, 0, 400, 800)), rm);
    CHECK(truthyJ(at(find(*mm.get("joined"), "add-money-sheet"), {"modal"})));
    // Kept mounted while closed (index 0): not a modal that takes Back.
    std::string rc = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "BottomSheetView", 20, R"({"testID":"add-money-sheet","modal":true,"index":0})", arr4(0, 0, 400, 800))});
    Json mc = query("measure", R"({"visibleOnly":false})", window(nv(20, 0, 0, 400, 800)), rc);
    CHECK(at(find(*mc.get("joined"), "add-money-sheet"), {"modal"}) == nullptr);
    std::string ro = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "BottomSheetView", 20, R"({"testID":"add-money-sheet","modal":true,"index":1})", arr4(0, 0, 400, 800))});
    CHECK(truthyJ(at(find(*query("measure", R"({"visibleOnly":false})", window(nv(20, 0, 0, 400, 800)), ro).get("joined"), "add-money-sheet"), {"modal"})));
  }
  {  // An inline sheet at 60 %: the middle of the screen is on its card, inside a full-height host
     // that takes touches only where the card is: no overlay.
    std::string inl = window(nv(10, 0, 0, 400, 800, R"(,"order":2,"backgroundColor":"#F4F5F7FF")", rows) + "," +
                             nv(30, 0, 105, 400, 663, R"(,"order":9)", nv(31, 0, 320, 400, 448, R"(,"order":10,"backgroundColor":"#FFFFFFFF")")));
    std::string ri = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"list"})", arr4(0, 0, 400, 800)),
                            fiber(1, 5, "RCTView", 11, R"({"testID":"sh-bg-row-2"})", arr4(0, 300, 400, 44), press),
                            fiber(1, 5, "RCTView", 12, R"({"testID":"sh-bg-row-3"})", arr4(0, 400, 400, 44), press),
                            fiber(0, 5, "RCTView", 30, R"({"testID":"inline-host"})", arr4(0, 105, 400, 663)),
                            fiber(4, 5, "RCTView", 31, R"({"testID":"inline-card"})", arr4(0, 320, 400, 448), press)});
    CHECK(query("covered", R"({"min":0})", inl, ri).get("overlays")->a.empty());
  }
  // Without the sheet: no overlay (the app's own full-screen containers are not one).
  std::string plain = window(nv(10, 0, 0, 400, 800, R"(,"order":2,"backgroundColor":"#F4F5F7FF")", rows));
  CHECK(query("covered", R"({"min":0})", plain, r).get("overlays")->a.empty());
  // A native RedBox over the app is named, with its first text.
  std::string red = window(nv(10, 0, 0, 400, 800, R"(,"order":2)") + "," +
                           "{\"cls\":\"UIView\",\"testID\":\"redbox-error\",\"frame\":" + rect(0, 0, 400, 800) + ",\"screenFrame\":" + rect(0, 0, 400, 800) +
                           ",\"order\":20,\"children\":[" + nv(0, 10, 60, 380, 40, R"J(,"order":21,"textMetrics":{"text":"Invalid bottom sheet detent at index 2"})J") + "]}");
  Json m = query("measure", R"({"visibleOnly":false})", red, r);
  CHECK(str(at(&m, {"redBox", "message"})).find("Invalid bottom sheet detent") != std::string::npos);
}

TEST(elements_hidden_from_screen_readers_are_said_per_platform) {
  // finance-sample's ax screen: four pressable buttons, three hidden from screen readers in three ways.
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"ax-h","accessibilityElementsHidden":true})", arr4(0, 0, 400, 50)),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"ax-h-btn","accessibilityRole":"button"})", arr4(0, 0, 100, 40), press),
                         fiber(0, 5, "RCTView", 12, R"({"testID":"ax-n","importantForAccessibility":"no-hide-descendants"})", arr4(0, 60, 400, 50)),
                         fiber(3, 5, "RCTView", 13, R"({"testID":"ax-n-btn","accessibilityRole":"button"})", arr4(0, 60, 100, 40), press),
                         // React Native's View maps aria-hidden to the platform prop: the host carries only that.
                         fiber(0, 11, "View", 0, "null", "null", R"(,"ariaHidden":true)"),
                         fiber(5, 5, "RCTView", 14, R"({"testID":"ax-aria","accessibilityElementsHidden":true,"importantForAccessibility":"no-hide-descendants","accessibilityRole":"button"})", arr4(0, 120, 100, 40), press),
                         fiber(0, 5, "RCTView", 15, R"({"testID":"ax-plain","accessibilityRole":"button"})", arr4(0, 180, 100, 40), press)});
  auto hidden = [&](const char *platform, const char *id) {
    std::string native = window(nv(10, 0, 0, 400, 50, "", nv(11, 0, 0, 100, 40)) + "," + nv(12, 0, 60, 400, 50, "", nv(13, 0, 60, 100, 40)) + "," +
                                nv(14, 0, 120, 100, 40) + "," + nv(15, 0, 180, 100, 40));
    native.insert(1, std::string("\"platform\":\"") + platform + "\",");
    Json m = query("measure", R"({"visibleOnly":false})", native, r);
    Json t = query("touchmap", "{}", native, r);
    std::string a = str(at(find(*m.get("joined"), id), {"a11yHidden"})), b = str(at(find(*t.get("nodes"), id), {"a11yHidden"}));
    CHECK_EQ(a, b);  // measure and touchmap agree
    return a;
  };
  CHECK(hidden("ios", "ax-h-btn").find("accessibilityElementsHidden on ax-h") == 0);
  CHECK_EQ(hidden("android", "ax-h-btn"), "<missing>");  // the iOS prop does nothing on Android
  CHECK(hidden("android", "ax-n-btn").find("importantForAccessibility no-hide-descendants on ax-n") == 0);
  CHECK_EQ(hidden("ios", "ax-n-btn"), "<missing>");
  CHECK_EQ(hidden("ios", "ax-aria"), "aria-hidden");
  CHECK_EQ(hidden("android", "ax-aria"), "aria-hidden");
  CHECK_EQ(hidden("ios", "ax-plain"), "<missing>");
}

TEST(a_library_view_its_library_slid_down_is_not_overflowing_or_off_screen) {
  // finance-sample's Add money sheet (@swmansion/react-native-bottom-sheet): BottomSheetView's shadow
  // node gives its children a content origin offset (the card at its detent, 359 pt down; parked at
  // the screen's height when closed). React's layout and the native frames agree on 0,359 390x844:
  // the card reaches past the screen bottom on purpose. Neither it nor its ancestors are flagged.
  for (double y : {359.0, 844.0}) {
    std::string vr = R"(,"visibleRect":{"x":0,"y":)" + std::to_string(y) + R"(,"w":390,"h":)" + std::to_string(844 - y) + "}";
    std::string native = window(nv(9, 0, 0, 390, 844, "", nv(10, 0, 0, 390, 844, "", nv(11, 0, y, 390, 844, vr, nv(12, 0, y, 390, 797, vr)))), 390, 844);
    std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RNCSafeAreaProvider", 9, "{}", arr4(0, 0, 390, 844)),
                           fiber(1, 5, "BottomSheetView", 10, "{}", arr4(0, 0, 390, 844), R"(,"originOffset":[0,)" + std::to_string(y) + "]"),
                           fiber(2, 5, "BottomSheetSurfaceView", 11, "{}", arr4(0, y, 390, 844)),
                           fiber(3, 5, "BottomSheetContentWrapperView", 12, "{}", arr4(0, y, 390, 797))});
    Json f = query("squeezed", R"({"visibleOnly":false})", native, r);
    CHECK(f.get("nodes")->a.empty());
  }
  // Without the offset (an app View laid out past the screen), the same layout is still reported.
  std::string native = window(nv(9, 0, 0, 390, 844, "", nv(10, 0, 0, 390, 844, "", nv(11, 0, 359, 390, 844))), 390, 844);
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 9, "{}", arr4(0, 0, 390, 844)),
                         fiber(1, 5, "RCTView", 10, "{}", arr4(0, 0, 390, 844)), fiber(2, 5, "RCTView", 11, R"({"testID":"card"})", arr4(0, 359, 390, 844))});
  Json f = query("squeezed", R"({"visibleOnly":false})", native, r);
  CHECK(!f.get("nodes")->a.empty());
}

TEST(an_overflow_is_said_once_at_the_innermost_host) {
  // finance-sample's geo-away: a view 2000 pt to the right made every ancestor say "overflowing right
  // +1730". The host whose child sits outside it says it; its ancestors (whose children sit inside
  // them) do not.
  std::string native = window(nv(9, 0, 0, 390, 844, "", nv(10, 0, 0, 390, 844, "", nv(11, 0, 0, 390, 400, "", nv(12, 2000, 0, 100, 100)))), 390, 844);
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 9, R"({"testID":"screen"})", arr4(0, 0, 390, 844)),
                         fiber(1, 5, "RCTView", 10, R"({"testID":"safe"})", arr4(0, 0, 390, 844)),
                         fiber(2, 5, "RCTView", 11, R"({"testID":"geo-root"})", arr4(0, 0, 390, 400)),
                         fiber(3, 5, "RCTView", 12, R"({"testID":"geo-away"})", arr4(2000, 0, 100, 100))});
  Json f = query("fits", R"({"visibleOnly":false})", native, r);
  CHECK_EQ(str(at(find(*f.get("nodes"), "geo-root"), {"verdict"})), "overflowing");
  CHECK_EQ(str(at(find(*f.get("nodes"), "safe"), {"verdict"})), "fits");
  CHECK_EQ(str(at(find(*f.get("nodes"), "screen"), {"verdict"})), "fits");
  // A host that clips still says what it cuts off, however deep it spills from.
  std::string cn = window(nv(9, 0, 0, 390, 844, "", nv(10, 0, 0, 200, 200, R"(,"clips":true)", nv(11, 0, 0, 100, 100, "", nv(12, 150, 0, 100, 50)))), 390, 844);
  std::string cr = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 9, R"({"testID":"screen"})", arr4(0, 0, 390, 844)),
                          fiber(1, 5, "RCTView", 10, R"({"testID":"clip-box","style":{"overflow":"hidden"}})", arr4(0, 0, 200, 200)),
                          fiber(2, 5, "RCTView", 11, R"({"testID":"inner"})", arr4(0, 0, 100, 100)),
                          fiber(3, 5, "RCTView", 12, R"({"testID":"wide"})", arr4(150, 0, 100, 50))});
  Json cf = query("fits", R"({"visibleOnly":false})", cn, cr);
  CHECK_EQ(str(at(find(*cf.get("nodes"), "clip-box"), {"verdict"})), "clipping-content");
  CHECK_EQ(str(at(find(*cf.get("nodes"), "inner"), {"verdict"})), "overflowing");
}

TEST(a_cover_without_a_test_id_is_named_by_the_first_one_inside) {
  // The Add money sheet's card is an RCTView with no test id: named "around add-money-sheet".
  std::string native = window(nv(9, 0, 0, 390, 844, R"(,"order":1,"backgroundColor":"#FFFFFFFF")",
                                 nv(10, 0, 500, 390, 60, R"(,"order":2,"backgroundColor":"#EEEEEEFF")") + "," +
                                 nv(11, 0, 400, 390, 444, R"(,"order":3,"backgroundColor":"#FFFFFFFF")", nv(12, 0, 410, 390, 400, R"(,"order":4)"))), 390, 844);
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 9, R"({"testID":"home"})", arr4(0, 0, 390, 844)),
                         fiber(1, 5, "RCTView", 10, R"({"testID":"row-a"})", arr4(0, 500, 390, 60)),
                         fiber(1, 5, "RCTView", 11, "{}", arr4(0, 400, 390, 444)),
                         fiber(3, 5, "RCTView", 12, R"({"testID":"add-money-sheet"})", arr4(0, 410, 390, 400))});
  Json f = query("covered", R"({"min":0.01,"match":{"testID":"row-a"}})", native, r);
  const Json *by = at(find(*f.get("nodes"), "row-a"), {"coverage", "by"});
  CHECK(by && by->isArr() && !by->a.empty());
  if (by && by->isArr() && !by->a.empty()) CHECK_EQ(str(by->a[0].get("around")), "add-money-sheet");
  // The card itself has nothing with a test id inside; its sibling, the content, does: "near".
  std::string n2 = window(nv(9, 0, 0, 390, 844, R"(,"order":1,"backgroundColor":"#FFFFFFFF")",
                             nv(10, 0, 500, 390, 60, R"(,"order":2,"backgroundColor":"#EEEEEEFF")") + "," +
                             nv(13, 0, 400, 390, 444, R"(,"order":3)", nv(11, 0, 400, 390, 444, R"(,"order":4,"backgroundColor":"#FFFFFFFF")") + "," +
                                nv(12, 0, 410, 390, 400, R"(,"order":5)"))), 390, 844);
  std::string r2 = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 9, R"({"testID":"home"})", arr4(0, 0, 390, 844)),
                          fiber(1, 5, "RCTView", 10, R"({"testID":"row-a"})", arr4(0, 500, 390, 60)),
                          fiber(1, 5, "BottomSheetView", 13, "{}", arr4(0, 400, 390, 444)),
                          fiber(3, 5, "RCTView", 11, "{}", arr4(0, 400, 390, 444)),
                          fiber(3, 5, "RCTView", 12, R"({"testID":"add-money-sheet"})", arr4(0, 410, 390, 400))});
  Json f2 = query("covered", R"({"min":0.01,"match":{"testID":"row-a"}})", n2, r2);
  const Json *by2 = at(find(*f2.get("nodes"), "row-a"), {"coverage", "by"});
  CHECK(by2 && by2->isArr() && !by2->a.empty());
  if (by2 && by2->isArr() && !by2->a.empty()) CHECK_EQ(str(by2->a[0].get("near")), "add-money-sheet");
  // A full-screen pointerEvents none container that draws nothing (React Native's debugging overlay,
  // a root wrapper) is not named after a sibling.
  std::string n3 = window(nv(9, 0, 0, 390, 844, "", nv(20, 0, 0, 390, 60, "") + "," + nv(21, 0, 0, 390, 844, "")), 390, 844);
  std::string r3 = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 9, "{}", arr4(0, 0, 390, 844)),
                          fiber(1, 5, "RCTView", 20, R"({"testID":"tab-bar"})", arr4(0, 0, 390, 60)),
                          fiber(1, 5, "RCTView", 21, R"({"pointerEvents":"none"})", arr4(0, 0, 390, 844))});
  Json f3 = query("layers", R"({"at":{"x":195,"y":30}})", n3, r3);
  // React Native's DebuggingOverlay: the overlay itself sets nothing, a parent has pointerEvents none.
  std::string n5 = window(nv(9, 0, 0, 390, 844, "", nv(20, 0, 0, 390, 60, "") + "," + nv(22, 0, 0, 390, 844, "", nv(23, 0, 0, 390, 844, ""))), 390, 844);
  std::string r5 = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 9, "{}", arr4(0, 0, 390, 844)),
                          fiber(1, 5, "RCTView", 20, R"({"testID":"tab-bar"})", arr4(0, 0, 390, 60)),
                          fiber(1, 5, "RCTView", 22, R"({"pointerEvents":"none"})", arr4(0, 0, 390, 844)),
                          fiber(3, 5, "DebuggingOverlay", 23, "{}", arr4(0, 0, 390, 844))});
  Json f5 = query("layers", R"({"at":{"x":195,"y":30}})", n5, r5);
  CHECK(f5.dump().find("DebuggingOverlay") != std::string::npos);
  CHECK(f5.dump().find("near") == std::string::npos);
  CHECK(f3.dump().find("\"views\"") != std::string::npos || f3.dump().find("\"stack\"") != std::string::npos);
  CHECK(f3.dump().find("near") == std::string::npos);
}

TEST(squeezed_leaves_out_the_logbox_toast) {
  // fair-toucan (iPhone): check listed the LogBox toast's truncated message as an app problem.
  std::string tm = R"(,"textMetrics":{"natural":{"w":400,"h":20},"wrapped":{"w":118,"h":80},"lines":4,"truncated":true})";
  std::string native = window(nv(9, 0, 0, 390, 844, "", nv(11, 10, 700, 300, 20, tm) + "," + nv(12, 10, 760, 300, 20, tm)), 390, 844);
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 9, "{}", arr4(0, 0, 390, 844)),
                         fiber(1, 5, "RCTText", 11, R"({"testID":"app-label"})", arr4(10, 700, 300, 20)),
                         fiber(1, 0, "LogBoxNotification", 0, "{}"),
                         fiber(3, 5, "RCTText", 12, R"({"testID":"toast-message"})", arr4(10, 760, 300, 20))});
  Json f = query("squeezed", R"({"visibleOnly":false})", native, r);
  CHECK(find(*f.get("nodes"), "app-label") != nullptr);
  CHECK(find(*f.get("nodes"), "toast-message") == nullptr);
}

TEST(text_nobody_can_read_is_invisible_text) {
  // finance-sample's dm-native-text: drawn with alpha 0; a label the colour of the card under it; and
  // a normal one.
  std::string tm = R"(,"textMetrics":{"natural":{"w":80,"h":20},"wrapped":{"w":80,"h":20},"lines":1,"truncated":false})";
  std::string native = window(nv(10, 0, 0, 400, 300, R"(,"order":2,"backgroundColor":"#FFFFFFFF")",
                                 nv(11, 10, 10, 100, 20, std::string(R"(,"order":3,"style":{"text":{"color":"#000D3000"}})") + tm) + "," +
                                 nv(12, 10, 40, 100, 20, std::string(R"(,"order":4,"style":{"text":{"color":"#FEFEFEFF"}})") + tm) + "," +
                                 nv(13, 10, 70, 100, 20, std::string(R"(,"order":5,"style":{"text":{"color":"#111113FF"}})") + tm)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"card"})", arr4(0, 0, 400, 300)),
                         fiber(1, 5, "RCTText", 11, R"({"testID":"dm-native-text"})", arr4(10, 10, 100, 20)),
                         fiber(1, 5, "RCTText", 12, R"({"testID":"white-on-white"})", arr4(10, 40, 100, 20)),
                         fiber(1, 5, "RCTText", 13, R"({"testID":"normal"})", arr4(10, 70, 100, 20))});
  Json f = query("fits", R"({"visibleOnly":false})", native, r);
  CHECK_EQ(str(at(find(*f.get("nodes"), "dm-native-text"), {"verdict"})), "invisible-text");
  // Over an opaque image (no single colour) under the white card: nothing is compared.
  std::string withImage = window(nv(10, 0, 0, 400, 300, R"(,"order":2,"backgroundColor":"#FFFFFFFF")",
                                    nv(14, 0, 30, 400, 40, R"(,"order":3,"contentOpacity":"opaque","backgroundColor":"#FFFFFFFF","cls":"RCTImageView")") + "," +
                                    nv(12, 10, 40, 100, 20, std::string(R"(,"order":4,"style":{"text":{"color":"#FEFEFEFF"}})") + tm)));
  std::string r2 = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"card"})", arr4(0, 0, 400, 300)),
                          fiber(1, 5, "RCTImageView", 14, R"({"testID":"photo"})", arr4(0, 30, 400, 40)),
                          fiber(1, 5, "RCTText", 12, R"({"testID":"white-on-photo"})", arr4(10, 40, 100, 20))});
  Json f2 = query("fits", R"({"visibleOnly":false})", withImage, r2);
  CHECK_EQ(str(at(find(*f2.get("nodes"), "white-on-photo"), {"verdict"})), "fits");
  // White text on a translucent dark panel over a white page (React Native's LogBox): readable.
  std::string scrim = window(nv(10, 0, 0, 400, 300, R"(,"order":2,"backgroundColor":"#FFFFFFFF")",
                                nv(14, 0, 30, 400, 40, R"(,"order":3,"backgroundColor":"#1E1E1EE6")") + "," +
                                nv(12, 10, 40, 100, 20, std::string(R"(,"order":4,"style":{"text":{"color":"#FFFFFFFF"}})") + tm)));
  std::string r4 = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"card"})", arr4(0, 0, 400, 300)),
                          fiber(1, 5, "RCTView", 14, R"({"testID":"panel"})", arr4(0, 30, 400, 40)),
                          fiber(1, 5, "RCTText", 12, R"({"testID":"white-on-scrim"})", arr4(10, 40, 100, 20))});
  Json f4 = query("fits", R"({"visibleOnly":false})", scrim, r4);
  CHECK_EQ(str(at(find(*f4.get("nodes"), "white-on-scrim"), {"verdict"})), "fits");
  CHECK_EQ(str(at(find(*f.get("nodes"), "white-on-white"), {"verdict"})), "invisible-text");
  CHECK_EQ(str(at(find(*f.get("nodes"), "normal"), {"verdict"})), "fits");
}

TEST(layers_coverage_overlays_touch_and_z_conflicts) {
  // Screen 400x800. Content (10, white) holds a toast (30) drawn before the header (20), a button
  // (50), and two overlapping cards (60 with zIndex 2, 61 drawn later because of its native z).
  // A translucent backdrop (40, 40 % ink) is drawn last over everything.
  auto build = [](const std::string &backdropPE) {
    std::string native = window(
        nv(10, 0, 0, 400, 800, R"(,"order":2,"backgroundColor":"#FFFFFFFF")",
           nv(30, 20, 50, 360, 60, R"(,"order":3,"backgroundColor":"#0E1726FF")") + "," +
           nv(50, 100, 400, 200, 50, R"(,"order":4,"backgroundColor":"#3B5BFDFF")") + "," +
           nv(60, 20, 600, 200, 100, R"(,"order":5,"backgroundColor":"#FF0000FF")") + "," +
           nv(61, 120, 600, 200, 100, R"(,"order":6,"backgroundColor":"#00FF00FF","z":6)")) + "," +
        nv(20, 0, 0, 400, 100, R"(,"order":7,"backgroundColor":"#F4F5F7FF")") + "," +
        nv(40, 0, 0, 400, 800, R"(,"order":8,"backgroundColor":"#0E172666")"));
    std::string r = react({
        fiber(-1, 3, nullptr, 0, "null"),
        fiber(0, 5, "RCTView", 10, R"({"testID":"content"})", arr4(0, 0, 400, 800)),
        fiber(1, 5, "RCTView", 30, R"({"testID":"toast"})", arr4(20, 50, 360, 60)),
        fiber(1, 5, "RCTView", 50, R"({"testID":"button"})", arr4(100, 400, 200, 50), R"(,"handlers":["onClick","onResponderGrant"])"),
        fiber(1, 5, "RCTView", 60, R"({"testID":"card-a","style":{"zIndex":2}})", arr4(20, 600, 200, 100)),
        fiber(1, 5, "RCTView", 61, R"({"testID":"card-b"})", arr4(120, 600, 200, 100)),
        fiber(0, 5, "RCTView", 20, R"({"testID":"header"})", arr4(0, 0, 400, 100)),
        fiber(0, 5, "RCTView", 40, std::string(R"({"testID":"backdrop","pointerEvents":")") + backdropPE + R"("})", arr4(0, 0, 400, 800)),
    });
    return std::make_pair(native, r);
  };
  auto [native, r] = build("auto");
  Json c = query("covered", R"({"min":0})", native, r);
  const Json *toast = find(*c.get("nodes"), "toast");
  CHECK(toast != nullptr);
  // The header hides the toast from y 50 to 100, 83 % of it; a 10 x 10 sample grid reads 0.8.
  CHECK(num(at(toast, {"coverage", "opaque"})) >= 0.78 && num(at(toast, {"coverage", "opaque"})) <= 0.86);
  // Named first: the header that hides it (opaque, 80 %); then the backdrop tinting all of it.
  CHECK_EQ(str(at(&toast->get("coverage")->get("by")->a.at(0), {"testID"})), "header");
  CHECK(at(&toast->get("coverage")->get("by")->a.at(0), {"opaque"})->b);
  CHECK_EQ(num(at(&toast->get("coverage")->get("by")->a.at(0), {"share"})), 0.8);
  CHECK_EQ(str(at(&toast->get("coverage")->get("by")->a.at(1), {"testID"})), "backdrop");
  CHECK_EQ(num(at(&toast->get("coverage")->get("by")->a.at(1), {"share"})), 1);
  const Json *button = find(*c.get("nodes"), "button");
  CHECK(num(at(button, {"coverage", "opaque"})) == 0);
  CHECK(num(at(button, {"coverage", "translucent"})) == 1);
  // The backdrop is an overlay over the whole screen and takes the touches.
  const Json &ov = c.get("overlays")->a.at(0);
  CHECK_EQ(str(ov.get("testID")), "backdrop");
  CHECK_EQ(num(ov.get("coversScreen")), 1);
  CHECK(ov.get("blocksTouches")->b);
  // card-a declares zIndex 2 but card-b (native z 6) is drawn over it.
  const Json &cf = c.get("zConflicts")->a.at(0);
  CHECK_EQ(str(at(&cf, {"drawnAbove", "testID"})), "card-b");
  CHECK_EQ(str(at(&cf, {"declaredAbove", "testID"})), "card-a");

  // At the button: the stack top-down, and the touch goes to the backdrop, not the button.
  Json l = query("layers", R"({"at":{"x":200,"y":425}})", native, r);
  CHECK_EQ(str(at(&l.get("stack")->a.at(0), {"testID"})), "backdrop");
  CHECK_EQ(str(at(&l.get("stack")->a.at(1), {"testID"})), "button");
  CHECK_EQ(str(at(&l, {"touch", "hit", "testID"})), "backdrop");
  CHECK(at(&l, {"touch", "receiver"}) == nullptr);  // the backdrop has no handlers: the tap does nothing
  // With pointerEvents="none" the backdrop lets touches through to the button.
  auto [native2, r2] = build("none");
  Json l2 = query("layers", R"({"at":{"x":200,"y":425}})", native2, r2);
  CHECK_EQ(str(at(&l2, {"touch", "hit", "testID"})), "button");
  CHECK_EQ(str(at(&l2, {"touch", "receiver", "testID"})), "button");
  Json c2 = query("covered", R"({"min":0})", native2, r2);
  CHECK(!c2.get("overlays")->a.at(0).get("blocksTouches")->b);
  // measure reports what covers an element.
  Json m = query("measure", R"({"visibleOnly":false,"match":{"testID":"toast"}})", native, r);
  CHECK(num(at(&m.get("joined")->a.at(0), {"coveredBy", "opaque"})) >= 0.78);
  CHECK_EQ(str(query("layers", "{}", native, r).get("error")), "layers needs at: {x, y}");
}

TEST(layers_nested_pressables_card_and_button) {
  // A card (10) with a button (11) inside it; both have handlers.
  auto run = [](const std::string &cardHandlers) {
    std::string native = window(nv(10, 0, 100, 400, 200, R"(,"order":2,"backgroundColor":"#FFFFFFFF")", nv(11, 250, 220, 120, 44, R"(,"order":3,"backgroundColor":"#3B5BFDFF")")));
    std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                           fiber(0, 5, "RCTView", 10, R"({"testID":"card"})", arr4(0, 100, 400, 200), ",\"handlers\":" + cardHandlers),
                           fiber(1, 5, "RCTView", 11, R"({"testID":"card-button"})", arr4(250, 220, 120, 44), R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])")});
    return query("layers", R"({"at":{"x":310,"y":242}})", native, r);
  };
  // Plain nested Pressables: the button wins in the bubble phase; the card is a competitor.
  Json a = run(R"(["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])");
  CHECK_EQ(str(at(&a, {"touch", "hit", "testID"})), "card-button");
  CHECK_EQ(str(at(&a, {"touch", "receiver", "testID"})), "card-button");
  CHECK_EQ(str(at(&a, {"touch", "receiver", "decidedIn"})), "bubble");
  CHECK_EQ(str(at(&a.get("touch")->get("competitors")->a.at(0), {"testID"})), "card");
  // The card has a capture handler: it may take the touch before the button is asked (whether it
  // does is decided at run time, so the button stays the predicted receiver).
  Json b = run(R"(["onStartShouldSetResponderCapture","onResponderGrant","onResponderRelease"])");
  CHECK_EQ(str(at(&b, {"touch", "receiver", "testID"})), "card-button");
  CHECK_EQ(str(at(&b.get("touch")->get("mayCapture")->a.at(0), {"testID"})), "card");
}

TEST(touchmap_disabled_pointer_events_hit_slop_and_sheets) {
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  // row (10) with a chevron (11, hitSlop 12) at its right; a disabled button (12); a read-only input
  // (13, pointerEvents none); a list row (14) under an open sheet (15) that takes touches.
  std::string native = window(
      nv(10, 0, 100, 400, 60, R"(,"order":2,"backgroundColor":"#FFFFFFFF")", nv(11, 340, 110, 40, 40, R"(,"order":3)")) + "," +
      nv(12, 0, 200, 200, 44, R"(,"order":4,"backgroundColor":"#3B5BFDFF")") + "," +
      nv(13, 0, 260, 100, 30, R"(,"order":5,"contents":true)") + "," +
      nv(14, 0, 500, 400, 60, R"(,"order":6,"backgroundColor":"#FFFFFFFF")") + "," +
      nv(15, 0, 400, 400, 400, R"(,"order":9,"backgroundColor":"#FFFFFFFF")"));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"row"})", arr4(0, 100, 400, 60), press),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"chevron","hitSlop":12})", arr4(340, 110, 40, 40), press),
                         fiber(0, 5, "RCTView", 12, R"({"testID":"next","accessibilityState":{"disabled":true}})", arr4(0, 200, 200, 44), press),
                         fiber(0, 5, "RCTSinglelineTextInputView", 13, R"({"testID":"percent","pointerEvents":"none"})", arr4(0, 260, 100, 30), press),
                         fiber(0, 5, "RCTView", 14, R"({"testID":"list-row"})", arr4(0, 500, 400, 60), press),
                         fiber(0, 5, "RCTView", 15, R"({"testID":"sheet"})", arr4(0, 400, 400, 400), press)});
  // x 330 is 10 pt left of the chevron, inside its slop: the chevron takes it.
  Json l = query("layers", R"({"at":{"x":330,"y":130}})", native, r);
  CHECK_EQ(str(at(&l, {"touch", "receiver", "testID"})), "chevron");
  CHECK(truthyJ(at(&l, {"touch", "viaHitSlop"})));
  // Relations to a target: the chevron is inside the row; the sheet is unrelated to the list row.
  Json lr = query("layers", R"({"at":{"x":330,"y":130},"target":"row"})", native, r);
  CHECK_EQ(str(at(&lr, {"touch", "hit", "relation"})), "inside");
  CHECK_EQ(str(at(&lr, {"touch", "receiver", "relation"})), "inside");
  Json lc = query("layers", R"({"at":{"x":330,"y":130},"target":"chevron"})", native, r);
  CHECK_EQ(str(at(&lc, {"touch", "hit", "relation"})), "self");
  Json ls = query("layers", R"({"at":{"x":200,"y":530},"target":"list-row"})", native, r);
  CHECK_EQ(str(at(&ls, {"touch", "hit", "relation"})), "unrelated");
  Json lp = query("layers", R"({"at":{"x":100,"y":130},"target":"chevron"})", native, r);
  CHECK_EQ(str(at(&lp, {"touch", "hit", "relation"})), "ancestor");
  CHECK_EQ(num(at(&lr, {"target", "count"})), 1);
  Json lt = query("layers", R"({"at":{"x":330,"y":130},"target":"row","targetTag":10})", native, r);
  CHECK_EQ(str(at(&lt, {"touch", "hit", "relation"})), "inside");
  Json lx = query("layers", R"({"at":{"x":330,"y":130},"target":"row","targetTag":999})", native, r);
  CHECK(!truthyJ(at(&lx, {"target", "found"})));
  Json ln = query("layers", R"({"at":{"x":100,"y":130},"target":"nope"})", native, r);
  CHECK(!truthyJ(at(&ln, {"target", "found"})));
  Json ld = query("layers", R"({"at":{"x":100,"y":220}})", native, r);
  CHECK(truthyJ(at(&ld, {"touch", "receiver", "disabled"})));
  Json l2 = query("layers", R"({"at":{"x":300,"y":130}})", native, r);
  CHECK_EQ(str(at(&l2, {"touch", "receiver", "testID"})), "row");
  Json m = query("touchmap", "{}", native, r);
  auto nodes = m.get("nodes");
  CHECK(find(*nodes, "percent") == nullptr);
  CHECK(find(*nodes, "next") && truthyJ(find(*nodes, "next")->get("disabled")));
  CHECK(find(*nodes, "list-row") && str(at(find(*nodes, "list-row"), {"coveredBy", "testID"})) == "sheet");
  CHECK(find(*nodes, "row") && !find(*nodes, "row")->get("coveredBy"));
  CHECK(find(*nodes, "chevron") && !find(*nodes, "chevron")->get("coveredBy"));
}

TEST(touch_passes_through_native_containers) {
  // A full-screen native container (no React tag) over the screen that passes touches through, like
  // react-native-screens' floating tab-bar container: the button under it gets the touch.
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string native = window(nv(50, 100, 100, 44, 44, R"(,"order":2,"backgroundColor":"#FFFFFFFF")") + "," +
                              "{\"cls\":\"_UIFloatingBarContainerView\",\"frame\":" + rect(0, 0, 400, 800) + ",\"screenFrame\":" + rect(0, 0, 400, 800) +
                              ",\"visibleRect\":" + rect(0, 0, 400, 800) + ",\"screenVisibleRect\":" + rect(0, 0, 400, 800) +
                              ",\"hidden\":false,\"alpha\":1,\"order\":9,\"passThrough\":true,\"children\":[]}");
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 50, R"({"testID":"bell"})", arr4(100, 100, 44, 44), press)});
  Json l = query("layers", R"({"at":{"x":120,"y":120}})", native, r);
  CHECK_EQ(str(at(&l, {"touch", "receiver", "testID"})), "bell");
  Json m = query("touchmap", "{}", native, r);
  auto bell = find(*m.get("nodes"), "bell");
  CHECK(bell && !bell->get("coveredBy"));
  // Without the pass-through flag, the platform's own hit test (nativeHit) still puts the touch on the bell.
  std::string native2 = window(nv(50, 100, 100, 44, 44, R"(,"order":2,"backgroundColor":"#FFFFFFFF","nativeHit":true)") + "," +
                               "{\"cls\":\"FloatingBarHostingView\",\"frame\":" + rect(0, 0, 400, 800) + ",\"screenFrame\":" + rect(0, 0, 400, 800) +
                               ",\"visibleRect\":" + rect(0, 0, 400, 800) + ",\"screenVisibleRect\":" + rect(0, 0, 400, 800) +
                               ",\"hidden\":false,\"alpha\":1,\"order\":9,\"children\":[]}");
  Json l2 = query("layers", R"({"at":{"x":120,"y":120}})", native2, r);
  CHECK_EQ(str(at(&l2, {"touch", "receiver", "testID"})), "bell");
  CHECK_EQ(str(at(&l2, {"touch", "source"})), "platform hit test");
  CHECK(at(&l2, {"touch", "model"}) != nullptr);
}

TEST(native_views_sharing_a_react_tag_resolve_to_reacts_view) {
  // An app's own native view (an ad SDK view with id 10) comes first in the tree; React's view with
  // tag 10 is 200x40. Join, coverage and touches all use React's view.
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"buy"})", arr4(20, 100, 200, 40), press)});
  for (int reversed = 0; reversed < 2; reversed++) {
  std::string ad = nv(10, 0, 500, 320, 250, R"(,"order":1,"cls":"NativeAdView")");
  std::string rn = nv(10, 20, 100, 200, 40, R"(,"order":2,"backgroundColor":"#3B5BFDFF")");
  std::string native = window(reversed ? rn + "," + ad : ad + "," + rn);
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  auto j = find(*m.get("joined"), "buy");
  CHECK(j && num(at(j, {"native", "frame", "y"})) == 100);
  CHECK(j && !truthyJ(j->get("mismatch")));
  CHECK(m.get("duplicateTags") && m.get("duplicateTags")->a.size() == 1);
  Json l = query("layers", R"({"at":{"x":100,"y":120}})", native, r);
  CHECK_EQ(str(at(&l, {"touch", "receiver", "testID"})), "buy");
  Json t = query("touchmap", "{}", native, r);
  auto b = find(*t.get("nodes"), "buy");
  CHECK(b && num(at(b, {"at", "y"})) == 120);
  }
}

TEST(exceeds_screen_ignores_moved_content_and_uses_the_window) {
  auto verdictOf = [](const std::string &native, const std::string &r, const char *id) {
    Json j = query("fits", R"({"visibleOnly":false})", native, r);
    auto n = find(*j.get("nodes"), id);
    return n ? str(n->get("verdict")) : std::string("missing");
  };
  // A sheet at a snap point: a full-height view pushed half off the bottom.
  std::string sheetNative = window(nv(20, 0, 400, 400, 800, R"(,"transformed":true)"));
  std::string plainNative = window(nv(20, 0, 400, 400, 800));
  std::string sheet = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 20, R"({"testID":"sheet"})", arr4(0, 400, 400, 800))});
  CHECK_EQ(verdictOf(sheetNative, sheet, "sheet"), "fits");             // moved natively
  CHECK_EQ(verdictOf(plainNative, sheet, "sheet"), "exceeds-screen");   // a real overflow
  std::string declared = react({fiber(-1, 3, nullptr, 0, "null"),
                                fiber(0, 5, "RCTView", 20, R"({"testID":"sheet","style":{"transform":[{"translateY":400}]}})", arr4(0, 400, 400, 800))});
  CHECK_EQ(verdictOf(plainNative, declared, "sheet"), "fits");          // moved by a declared transform
  std::string animated = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 1, "AnimatedComponent(View)", 0, "{}"),
                                fiber(1, 5, "RCTView", 20, R"({"testID":"sheet"})", arr4(0, 400, 400, 800))});
  CHECK_EQ(verdictOf(plainNative, animated, "sheet"), "fits");          // driven by Reanimated
  // iPad split view: the app's window is 300 wide on a 1024 screen; a 320-wide banner overflows it.
  std::string split = "{\"screen\":{\"w\":1024,\"h\":768},\"windows\":[" + nv(1, 0, 0, 300, 768, "", nv(30, 0, 0, 320, 60)) + "]}";
  std::string banner = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 30, R"({"testID":"banner"})", arr4(0, 0, 320, 60))});
  CHECK_EQ(verdictOf(split, banner, "banner"), "exceeds-screen");
}

TEST(coverage_counts_opaque_images_and_unknown_content) {
  // A price label under: an opaque photo (hidden), a Skia canvas (may be hidden), a translucent tint.
  auto cover = [](const std::string &over) {
    std::string native = window(nv(10, 0, 100, 400, 200, R"(,"order":1,"contents":true)") + "," + over);
    std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTText", 10, R"({"testID":"price"})", arr4(0, 100, 400, 200))});
    Json j = query("covered", "{}", native, r);
    auto n = find(*j.get("nodes"), "price");
    return n ? *n->get("coverage") : Json();
  };
  Json photo = cover(nv(11, 0, 0, 400, 800, R"(,"order":2,"cls":"RCTImageComponentView","contents":true,"contentOpacity":"opaque")"));
  CHECK(photo.get("opaque") && photo.get("opaque")->n >= 0.99);
  Json skia = cover(nv(11, 0, 0, 400, 800, R"(,"order":2,"cls":"SkiaView","contents":true,"contentOpacity":"unknown")"));
  CHECK(skia.get("opaque") && skia.get("opaque")->n == 0);
  CHECK(skia.get("unknown") && skia.get("unknown")->n >= 0.99);
  Json tint = cover(nv(11, 0, 0, 400, 800, R"(,"order":2,"backgroundColor":"#00000033")"));
  CHECK(tint.get("translucent") && tint.get("translucent")->n >= 0.99);
  CHECK(!tint.get("unknown"));
  // The fits status of a label fully under an opaque photo is "covered".
  std::string native = window(nv(10, 0, 100, 400, 200, R"(,"order":1,"contents":true)") + "," +
                              nv(11, 0, 0, 400, 800, R"(,"order":2,"contents":true,"contentOpacity":"opaque")"));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTText", 10, R"({"testID":"price"})", arr4(0, 100, 400, 200))});
  Json f = query("fits", R"({"visibleOnly":false})", native, r);
  CHECK_EQ(str(at(find(*f.get("nodes"), "price"), {"status"})), "covered");
}

TEST(gesture_handler_and_native_taps_are_predicted_as_measured) {
  // Measured on iOS and Android (example RNGHFixtures): a RectButton inside a Pressable card fires
  // both; an RNGH tap detector fires; a pan detector takes no tap; a Pressable inside a tap detector
  // fires both; a Pressable inside a pan detector fires alone.
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  const char *rnghProps = R"(,"handlers":["onStartShouldSetResponder","onResponderTerminationRequest"])";
  auto gest = [](const char *kind, bool continuous) {
    return std::string(R"(,"gestures":[{"kind":")") + kind + R"(","tag":5,"enabled":true,"continuous":)" + (continuous ? "true" : "false") + "}]";
  };
  std::string native = window(
      // card 10 > button component 11 > button content view (untagged) with the RNGH button
      nv(10, 0, 0, 400, 100, R"(,"order":1)", nv(11, 20, 40, 160, 40, R"(,"order":2)",
         "{\"cls\":\"RNGestureHandlerButton\",\"frame\":" + rect(20, 40, 160, 40) + ",\"screenFrame\":" + rect(20, 40, 160, 40) +
         ",\"visibleRect\":" + rect(20, 40, 160, 40) + ",\"screenVisibleRect\":" + rect(20, 40, 160, 40) +
         ",\"hidden\":false,\"alpha\":1,\"order\":3" + gest("button", false) + ",\"children\":[]}")) + "," +
      nv(20, 0, 120, 400, 60, std::string(R"(,"order":4)") + gest("tap", false), nv(21, 0, 120, 400, 60, R"(,"order":5)")) + "," +
      nv(30, 0, 200, 400, 60, std::string(R"(,"order":6)") + gest("pan", true), nv(31, 0, 200, 400, 60, R"(,"order":7)")) + "," +
      nv(40, 0, 280, 400, 60, std::string(R"(,"order":8)") + gest("tap", false), nv(41, 20, 290, 100, 40, R"(,"order":9)")) + "," +
      nv(50, 0, 360, 400, 60, std::string(R"(,"order":10)") + gest("pan", true), nv(51, 20, 370, 100, 40, R"(,"order":11)")));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"card"})", arr4(0, 0, 400, 100), press),
                         fiber(1, 5, "RNGestureHandlerButton", 11, R"({"testID":"rb"})", arr4(20, 40, 160, 40), rnghProps),
                         fiber(0, 5, "RNGestureHandlerDetector", 20, "{}", arr4(0, 120, 400, 60), rnghProps),
                         fiber(3, 5, "RCTView", 21, R"({"testID":"g-tap"})", arr4(0, 120, 400, 60)),
                         fiber(0, 5, "RNGestureHandlerDetector", 30, "{}", arr4(0, 200, 400, 60), rnghProps),
                         fiber(5, 5, "RCTView", 31, R"({"testID":"g-pan"})", arr4(0, 200, 400, 60)),
                         fiber(0, 5, "RNGestureHandlerDetector", 40, "{}", arr4(0, 280, 400, 60), rnghProps),
                         fiber(7, 5, "RCTView", 41, R"({"testID":"inner"})", arr4(20, 290, 100, 40), press),
                         fiber(0, 5, "RNGestureHandlerDetector", 50, "{}", arr4(0, 360, 400, 60), rnghProps),
                         fiber(9, 5, "RCTView", 51, R"({"testID":"pinpan"})", arr4(20, 370, 100, 40), press)});
  auto touch = [&](double x, double y) { Json l = query("layers", "{\"at\":{\"x\":" + std::to_string(x) + ",\"y\":" + std::to_string(y) + "}}", native, r); return *l.get("touch"); };
  Json rb = touch(100, 60);
  CHECK_EQ(str(at(&rb, {"receiver", "testID"})), "rb");
  CHECK_EQ(str(at(&rb, {"receiver", "decidedIn"})), "rngh-button");
  CHECK_EQ(str(at(&rb, {"alsoFires", "testID"})), "card");
  Json gt = touch(200, 150);
  CHECK_EQ(str(at(&gt, {"receiver", "type"})), "RNGestureHandlerDetector");
  CHECK_EQ(str(at(&gt, {"receiver", "decidedIn"})), "rngh-tap");
  CHECK(gt.get("alsoFires") == nullptr);
  Json gp = touch(200, 230);
  CHECK(gp.get("receiver") == nullptr);  // a pan takes no tap
  CHECK(gp.get("dragTakers") && gp.get("dragTakers")->a.size() == 1);
  Json in = touch(60, 310);
  CHECK_EQ(str(at(&in, {"receiver", "testID"})), "inner");
  CHECK_EQ(str(at(&in, {"alsoFires", "decidedIn"})), "rngh-tap");
  Json pp = touch(60, 390);
  CHECK_EQ(str(at(&pp, {"receiver", "testID"})), "pinpan");
  CHECK(pp.get("alsoFires") == nullptr);
  // touchmap lists the RNGH button and tap detector, not the pan detector.
  Json m = query("touchmap", "{}", native, r);
  CHECK(find(*m.get("nodes"), "rb") != nullptr);
  bool tapDetector = false, panDetector = false;
  for (auto &n : m.get("nodes")->a) {
    if (num(n.get("tag")) == 20) tapDetector = true;
    if (num(n.get("tag")) == 30) panDetector = true;
  }
  CHECK(tapDetector);
  CHECK(!panDetector);
}

TEST(a_tap_detector_inside_a_scroll_view_fires_alone) {
  const char *scrollProps = R"(,"handlers":["onStartShouldSetResponder","onStartShouldSetResponderCapture","onResponderGrant","onResponderRelease"])";
  std::string native = window(nv(2, 0, 0, 400, 800, R"(,"order":1,"scroll":true)",
                                 nv(20, 0, 100, 400, 60, R"(,"order":2,"gestures":[{"kind":"tap","tag":5,"enabled":true,"continuous":false}])", nv(21, 0, 100, 400, 60, R"(,"order":3)"))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTScrollView", 2, R"({"testID":"main"})", arr4(0, 0, 400, 800), scrollProps),
                         fiber(1, 5, "RNGestureHandlerDetector", 20, "{}", arr4(0, 100, 400, 60)),
                         fiber(2, 5, "RCTView", 21, R"({"testID":"g-tap"})", arr4(0, 100, 400, 60))});
  Json l = query("layers", R"({"at":{"x":200,"y":130}})", native, r);
  CHECK_EQ(str(at(&l, {"touch", "receiver", "decidedIn"})), "rngh-tap");
  CHECK(at(&l, {"touch", "alsoFires"}) == nullptr);
}

std::string screenAt(double scale, const std::string &children) {
  return "{\"screen\":{\"w\":400,\"h\":800,\"scale\":" + std::to_string(scale) + "},\"windows\":[" + nv(1, 0, 0, 400, 800, "", children) + "]}";
}

TEST(align_nodes_on_the_x_axis_relative_to_the_parent) {
  // card (padding 16) with title, price and icon on its left content edge, and badge 1 pt further in.
  std::string native = screenAt(3, nv(10, 0, 0, 400, 200, "", nv(11, 16, 16, 200, 20) + "," + nv(12, 16, 40, 120, 20) + "," +
                                                          nv(13, 16, 70, 24, 24) + "," + nv(14, 17, 100, 60, 20)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"card","style":{"padding":16}})", arr4(0, 0, 400, 200)),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"title"})", arr4(16, 16, 200, 20)),
                         fiber(1, 5, "RCTView", 12, R"({"testID":"price"})", arr4(16, 40, 120, 20)),
                         fiber(1, 5, "RCTView", 13, R"({"testID":"icon"})", arr4(16, 70, 24, 24)),
                         fiber(1, 5, "RCTView", 14, R"({"testID":"badge","style":{"marginLeft":1}})", arr4(17, 100, 60, 20))});
  Json a = query("align", R"({"target":"card","nodes":["title","price","icon","badge"],"axis":"x"})", native, r);
  const Json *x = at(&a, {"axes", "x"});
  CHECK(x != nullptr);
  if (!x) return;
  CHECK_EQ(str(x->get("shared")), "left");
  CHECK_EQ(num(x->get("sharedBy")), 3);
  CHECK(!truthyJ(x->get("aligned")));
  auto badge = find(*x->get("nodes"), "badge");
  CHECK(badge && str(at(badge, {"offsets", "left", "verdict"})) == "off");
  CHECK(badge && num(at(badge, {"offsets", "left", "px"})) == 3);
  CHECK(badge && num(at(badge, {"offsets", "left", "pt"})) == 1);
  CHECK(badge && badge->get("causes") && str(&badge->get("causes")->a[0]) == "marginLeft 1");
  CHECK(at(&a, {"axes", "y"}) == nullptr);
  CHECK_EQ(str(at(x, {"together", "edge"})), "left");
  CHECK_EQ(str(at(x, {"together", "verdict"})), "off");
  CHECK_EQ(num(at(x, {"together", "spreadPx"})), 3);
  // --expect right: nothing is on the right edge.
  Json e = query("align", R"({"target":"card","nodes":["title"],"axis":"x","expect":"right"})", native, r);
  CHECK(!truthyJ(at(&e, {"axes", "x", "aligned"})));
  // A missing node is reported, not silently skipped.
  Json m = query("align", R"({"target":"card","nodes":["nope"]})", native, r);
  CHECK(m.get("skipped") && m.get("skipped")->a.size() == 1);
}

TEST(align_tells_pixel_rounding_from_misalignment) {
  // Android 2.625: padding 12 dp is 31.5 px; Yoga puts the child at 31 px (11.8095 dp). Half a pixel
  // from the ideal edge is rounding, not an error.
  double childX = 31 / 2.625;
  std::string native = screenAt(2.625, nv(10, 0, 0, 400, 100, "", nv(11, childX, 12, 100, 20)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"row","style":{"padding":12}})", arr4(0, 0, 400, 100)),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"a"})", "[" + std::to_string(childX) + ",12,100,20]")});
  Json a = query("align", R"({"target":"row","axis":"x"})", native, r);
  auto n = find(*at(&a, {"axes", "x", "nodes"}), "a");
  CHECK(n && str(at(n, {"offsets", "left", "verdict"})) == "rounding");
  CHECK(truthyJ(at(&a, {"axes", "x", "aligned"})));
}

TEST(align_measures_text_by_its_type) {
  // A stretched Text with textAlign center: its box starts at the content edge, its letters are
  // centred. Vertically it is measured from cap height to baseline, not the line box.
  std::string tm = R"(,"textMetrics":{"text":"Total","lineBoxes":[{"left":150,"right":250,"top":0,"baseline":26,"bottom":32}],"font":{"size":20,"ascender":19,"descender":5,"capHeight":14,"xHeight":10}})";
  std::string native = screenAt(3, nv(10, 0, 0, 400, 100, "", nv(11, 0, 20, 400, 32, tm)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"header"})", arr4(0, 0, 400, 100)),
                         fiber(1, 5, "RCTText", 11, R"({"testID":"total","style":{"textAlign":"center","lineHeight":32}})", arr4(0, 20, 400, 32))});
  Json a = query("align", R"({"target":"header","axis":"both"})", native, r);
  auto x = find(*at(&a, {"axes", "x", "nodes"}), "total");
  CHECK(x && str(x->get("measuredOn")) == "text lines (the letters' extent)");
  CHECK(x && str(at(x, {"offsets", "center", "verdict"})) == "ok");
  CHECK(x && str(at(x, {"offsets", "left", "verdict"})) == "off");
  CHECK(x && num(at(x, {"boxOffsets", "left", "px"})) == 0);  // the box itself is at the edge
  CHECK_EQ(str(at(&a, {"axes", "x", "shared"})), "center");
  auto y = find(*at(&a, {"axes", "y", "nodes"}), "total");
  // Cap top at 20 + 26 - 14 = 32, baseline at 46: the letters' middle is 39, the header's 50.
  CHECK(y && num(at(y, {"offsets", "center", "pt"})) == -11);
  bool lineHeightCause = false;
  if (y && y->get("causes")) for (auto &c : y->get("causes")->a) lineHeightCause = lineHeightCause || c.s.rfind("lineHeight 32", 0) == 0;
  CHECK(lineHeightCause);
}

TEST(style_arrays_flatten_in_order) {
  std::string native = screenAt(3, nv(10, 0, 0, 400, 100));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"b","style":[{"height":12,"width":1},{"width":60,"marginLeft":1}]})", arr4(0, 0, 60, 12))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  auto n = find(*m.get("joined"), "b");
  CHECK(n && num(at(n, {"style", "width"})) == 60);
  CHECK(n && num(at(n, {"style", "marginLeft"})) == 1);
}

TEST(views_of_a_screen_outside_the_window_are_detached_not_flattened) {
  // Screen A is in the window with a flattened wrapper; screen B (a pushed-over or inactive tab
  // screen) is not: react-native-screens removed its views.
  std::string native = screenAt(3, nv(1, 0, 0, 400, 800, "", nv(20, 0, 0, 400, 800, "", nv(22, 10, 10, 100, 20))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RNSScreen", 20, R"({"testID":"a"})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RCTView", 21, R"({"testID":"a-wrap"})", arr4(10, 10, 100, 20)),
                         fiber(2, 5, "RCTView", 22, R"({"testID":"a-inner"})", arr4(10, 10, 100, 20)),
                         fiber(0, 5, "RNSScreen", 30, R"({"testID":"b"})", arr4(0, 0, 400, 800)),
                         fiber(4, 5, "RCTView", 31, R"({"testID":"b-wrap"})", arr4(0, 0, 400, 100)),
                         fiber(5, 5, "RCTText", 32, R"({"testID":"b-title"})", arr4(0, 0, 200, 20))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  auto st = [&](const char *id) { auto n = find(*m.get("joined"), id); return n ? str(n->get("status")) : std::string("none"); };
  CHECK_EQ(st("a-wrap"), "not-mounted");  // a View with a test id is never flattened: still mounting
  CHECK_EQ(st("b"), "detached");
  CHECK_EQ(st("b-wrap"), "detached");
  CHECK_EQ(st("b-title"), "detached");
  auto bt = find(*m.get("joined"), "b-title");
  CHECK(bt && str(at(bt, {"fit", "verdict"})) == "not-judged");  // not "fits"
}

TEST(a_page_sheet_moved_by_the_platform_shifts_its_react_layout) {
  // iOS page sheet: the platform puts the modal screen 47 pt down; Yoga lays it out at 0.
  std::string native = screenAt(3, nv(1, 0, 0, 390, 844, "", nv(40, 0, 47, 390, 753, "", nv(41, 0, 502, 290, 287))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RNSModalScreen", 40, R"({"testID":"sheet"})", arr4(0, 0, 390, 753)),
                         fiber(1, 5, "RCTView", 41, R"({"testID":"keypad"})", arr4(0, 455, 290, 287)),
                         fiber(2, 5, "RCTView", 42, R"({"testID":"key"})", arr4(10, 465, 100, 40))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  auto keypad = find(*m.get("joined"), "keypad");
  CHECK(keypad && !truthyJ(keypad->get("mismatch")));
  CHECK(keypad && num(at(keypad, {"react", "layout", "y"})) == 502);
  auto key = find(*m.get("joined"), "key");
  CHECK(key && num(at(key, {"react", "layout", "y"})) == 512);
  Json sq = query("squeezed", R"({"visibleOnly":false})", native, r);
  CHECK(sq.get("nodes") && sq.get("nodes")->a.empty());
}

TEST(touchmap_lists_continuous_gestures_with_their_offsets) {
  // A Gesture Handler pan on content inside a scroll view (the budgets month swipe), with no test id
  // on the detector: listed as a drag, named by the test id inside, with its activation offsets.
  std::string gest = R"(,"gestures":[{"kind":"pan","tag":3,"enabled":true,"continuous":true,"offsets":{"activeOffsetXStart":-10,"activeOffsetXEnd":10,"failOffsetYStart":-5,"failOffsetYEnd":5}}])";
  std::string native = screenAt(3, nv(10, 0, 0, 400, 800, "", nv(11, 0, 0, 400, 600, gest, nv(12, 0, 0, 400, 600))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTScrollView", 10, R"({"testID":"budgets-scroll"})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RNGestureHandlerDetector", 11, "{}", arr4(0, 0, 400, 600)),
                         fiber(2, 5, "RCTView", 12, R"({"testID":"budgets-content"})", arr4(0, 0, 400, 600))});
  Json tm = query("touchmap", "{}", native, r);
  const Json *dh = tm.get("dragHosts");
  CHECK(dh && dh->isArr() && dh->a.size() == 1);
  if (!dh || dh->a.empty()) return;
  const Json &d = dh->a[0];
  CHECK_EQ(str(d.get("label")), "budgets-content");
  CHECK_EQ(str(&d.get("gestures")->a[0]), "pan");
  CHECK_EQ(num(at(&d, {"offsets", "activeOffsetXEnd"})), 10);
  CHECK_EQ(str(d.get("inScrollView")), "budgets-scroll");
}

TEST(perf_nodes_names_why_a_view_is_native_and_finds_removable_wrappers) {
  // A collapsable={false} wrapper with one child: native only for that prop. A View with a testID
  // only. A flattened layout View (no native view). A chain of five single-child Views.
  std::string native = screenAt(3, nv(10, 0, 0, 400, 800, "", nv(11, 0, 0, 400, 100, "", nv(12, 0, 0, 400, 100)) + "," +
                                                                   nv(20, 0, 100, 400, 100) + "," + nv(30, 0, 200, 400, 100)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"style":{"backgroundColor":"white"}})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RCTView", 11, R"({"collapsable":false})", arr4(0, 0, 400, 100)),
                         fiber(2, 5, "RCTView", 12, R"({"testID":"inner"})", arr4(0, 0, 400, 100)),
                         fiber(1, 5, "RCTView", 20, R"({"testID":"tagged"})", arr4(0, 100, 400, 100)),
                         fiber(1, 5, "RCTView", 21, R"({"style":{"padding":4}})", arr4(0, 100, 400, 100)),  // flattened: no native view 21
                         fiber(5, 5, "RCTView", 22, "{}", arr4(0, 100, 400, 100)),
                         fiber(6, 5, "RCTView", 23, "{}", arr4(0, 100, 400, 100)),
                         fiber(7, 5, "RCTView", 24, "{}", arr4(0, 100, 400, 100)),
                         fiber(8, 5, "RCTView", 25, "{}", arr4(0, 100, 400, 100)),
                         fiber(1, 5, "RCTView", 30, R"({"style":{"opacity":0.5}})", arr4(0, 200, 400, 100))});
  Json m = query("perfnodes", "{}", native, r);
  CHECK_EQ(num(m.get("hosts")), 10);
  CHECK_EQ(num(m.get("nativeViews")), 5);
  CHECK_EQ(num(m.get("viewsFlattened")), 5);
  CHECK_EQ(num(m.get("viewsForTestIDOnly")), 2);
  const Json *rm = m.get("removable");
  CHECK(rm && rm->a.size() == 1);
  if (rm && rm->a.size() == 1) {
    CHECK_EQ(num(rm->a[0].get("tag")), 11);
    CHECK_EQ(str(rm->a[0].get("reason")), "collapsable={false}");
  }
  const Json *ch = m.get("chains");
  CHECK(ch && !ch->a.empty() && num(ch->a[0].get("length")) == 5);
}

TEST(perf_analysis_finds_wasted_renders_unstable_props_and_slow_commits) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.tag = "t";
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "tap press-me"}, {600, "swipe main"}};
  // Three renders of Row from its parent, none of its views updated; a memo Chip re-rendered for a
  // new onPress function twice; Counter rendered once and its text updated.
  for (int k = 0; k < 3; k++) {
    pf::RenderCommit rc;
    rc.t = 150 + k * 50;
    pf::Render row;
    row.type = "Row"; row.owner = "List"; row.kind = 0; row.cause = pf::CParent; row.hosts = {40, 41};
    rc.renders.push_back(row);
    if (k < 2) {
      pf::Render chip;
      chip.type = "Chip"; chip.owner = "Toolbar"; chip.kind = 15; chip.memo = true; chip.cause = pf::CProps; chip.keys = {"f:onPress"}; chip.hosts = {50};
      rc.renders.push_back(chip);
    }
    if (k == 0) {
      pf::Render counter;
      counter.type = "Counter"; counter.kind = 0; counter.cause = pf::CState; counter.hosts = {60};
      rc.renders.push_back(counter);
    }
    s.renders.push_back(rc);
  }
  pf::Commit c;
  c.t0 = 151; c.t1 = 160; c.mountT = 190; c.source = 1; c.affected = 3; c.cloned = 5; c.nodes = 100;
  c.mutations = {{16, 60, -1, "Paragraph", 1}};
  s.commits.push_back(c);
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);  // nothing before the first mark: no "before" window
  if (!iv || iv->a.empty()) return;
  CHECK_EQ(str(iv->a[0].get("label")), "tap press-me");
  CHECK_EQ(num(iv->a[0].get("screenDoneMs")), 90);
  auto has = [&](const char *rule, const char *needle) {
    for (auto &f : a.get("findings")->a) {
      if (str(f.get("rule")) == rule && str(f.get("message")).find(needle) != std::string::npos) return true;
    }
    return false;
  };
  CHECK(has("wasted-render", "Row rendered 3 times"));
  CHECK(has("unstable-prop", "memo(Chip)"));
  // Chip is memo already: unstable-prop says why it re-renders; no "wrap it in React.memo" beside it.
  CHECK(!has("wasted-render", "Chip"));
  for (auto &f : a.get("findings")->a) CHECK(!(str(f.get("message")).find("memo(") == std::string::npos && str(f.get("message")).find("Chip") != std::string::npos && str(f.get("message")).find("wrap it in React.memo") != std::string::npos));
  CHECK(has("slow-commit", "39.0 ms"));
  CHECK(!has("wasted-render", "Counter"));
}

TEST(perf_analysis_names_state_held_too_high_and_merges_repeats) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 2000;
  s.marks = {{100, "tap a"}, {1000, "tap b"}};
  for (double t : {200.0, 1100.0}) {
    pf::RenderCommit rc;
    rc.t = t;
    pf::Render app;
    app.type = "App"; app.kind = 0; app.cause = pf::CState; app.actualMs = 13; app.hosts = {1};
    rc.renders.push_back(app);
    for (int k = 0; k < 12; k++) {
      pf::Render r;
      r.type = k == 0 ? "Counter" : "Fixture" + std::to_string(k); r.kind = 0; r.cause = pf::CParent; r.parent = 0; r.hosts = {100 + k};
      if (k == 0) r.own = {500};  // its text, inside its view
      rc.renders.push_back(r);
    }
    s.renders.push_back(rc);
    pf::Commit c;
    c.t0 = t + 1; c.t1 = t + 2; c.mountT = t + 5; c.source = 1;
    c.mutations = {{16, 500, -1, "Paragraph", 1}};
    c.touched = {500, 100, 1};  // the counter's text changed: inside Counter's view, inside App's
    s.commits.push_back(c);
  }
  Json a = pf::analyze(s);
  int stateTooHigh = 0;
  for (auto &f : a.get("findings")->a) {
    if (str(f.get("rule")) == "state-too-high") {
      stateTooHigh++;
      CHECK(str(f.get("message")).find("App's state change rendered 12 components inside it (13.0 ms with them)") != std::string::npos);
      CHECK(str(f.get("message")).find("only 1 (Counter)") != std::string::npos);
      CHECK(num(f.get("interactions")) == 2);
    }
    CHECK(str(f.get("rule")) != "wasted-render");  // explained by the state finding
  }
  CHECK_EQ(stateTooHigh, 1);
}

TEST(a_view_not_created_yet_inside_a_shown_screen_is_mounting_not_detached) {
  // Android mounts a commit a moment after React has it: a new Text has a tag but no view yet.
  std::string native = screenAt(3, nv(1, 0, 0, 400, 800, "", nv(10, 0, 0, 400, 800)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"screen"})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RCTText", 11, R"({"testID":"month-next"})", arr4(300, 140, 40, 40))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  auto n = find(*m.get("joined"), "month-next");
  CHECK(n && str(n->get("status")) == "not-mounted");
}

TEST(perf_fabric_helpers_pair_commits_touch_parents_and_join_mounts_by_root) {
  namespace pf = uitq::perf;
  // Will / did per (thread, surface): a will with no did (a failed commit) is replaced, never ended.
  pf::CommitPairing p;
  p.will(1, 11, 0);
  p.will(2, 11, 1);  // another thread, same surface
  CHECK_EQ(p.did(1, 11), 0);
  CHECK_EQ(p.did(2, 11), 1);
  p.will(1, 11, 2);  // fails: no did
  p.will(1, 11, 3);
  CHECK_EQ(p.did(1, 11), 3);
  CHECK_EQ(p.did(1, 11), -1);
  // A removed view changes the view it was removed from, and everything around that.
  std::unordered_map<int, int> parentOf = {{20, 10}, {10, 1}};
  std::vector<pf::Mutation> ms = {{8, 30, 20, "View", 0}, {2, 30, -1, "View", 0}};
  auto touched = pf::touchedTags(parentOf, ms);
  std::set<int> t(touched.begin(), touched.end());
  CHECK(t.count(30) && t.count(20) && t.count(10) && t.count(1));
}

TEST(perf_analysis_stays_quiet_where_the_rules_would_guess) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 3000;
  // Twelve avatars each set state once in one commit: not an animation.
  pf::RenderCommit once;
  once.t = 100;
  for (int k = 0; k < 12; k++) {
    pf::Render r;
    r.type = "Avatar"; r.cause = pf::CState; r.hosts = {200 + k};
    once.renders.push_back(r);
  }
  s.renders.push_back(once);
  // A memo row given new data that changes what it shows: not an unstable prop.
  for (int k = 0; k < 3; k++) {
    pf::RenderCommit rc;
    rc.t = 1000 + k * 100;
    pf::Render row;
    row.type = "Row"; row.kind = 0; row.memo = true; row.cause = pf::CProps; row.keys = {"o:item"}; row.hosts = {300};
    rc.renders.push_back(row);
    s.renders.push_back(rc);
    pf::Commit c;
    c.t0 = rc.t + 1; c.t1 = rc.t + 2; c.mountT = rc.t + 4; c.source = 1;
    c.mutations = {{16, 300, -1, "Paragraph", 1}};
    c.touched = {300};
    s.commits.push_back(c);
  }
  // A screen mount laying out 300 new nodes: a first layout, not layout thrash.
  pf::Commit mount;
  mount.t0 = 2000; mount.t1 = 2003; mount.mountT = 2006; mount.source = 1; mount.affected = 300;
  mount.mutations = {{1, 400, -1, "View", 0}};
  s.commits.push_back(mount);
  Json a = pf::analyze(s);
  for (auto &f : a.get("findings")->a) {
    std::string rule = str(f.get("rule"));
    CHECK(rule != "animation-on-js");
    CHECK(rule != "unstable-prop");
    CHECK(rule != "layout-thrash");
    CHECK(rule != "wasted-render");
  }
  // One instance setting state in twenty commits within a second: an animation in state.
  pf::Session s2;
  s2.start = 0;
  s2.stop = 2000;
  for (int k = 0; k < 20; k++) {
    pf::RenderCommit rc;
    rc.t = 100 + k * 16;
    pf::Render r;
    r.type = "Spinner"; r.cause = pf::CState; r.hosts = {500};
    rc.renders.push_back(r);
    s2.renders.push_back(rc);
  }
  bool animation = false;
  Json a2 = pf::analyze(s2);
  for (auto &f : a2.get("findings")->a) animation = animation || str(f.get("rule")) == "animation-on-js";
  CHECK(animation);
}

TEST(perf_tool_time_counts_only_the_first_walk_and_marks_can_be_taken_back) {
  namespace pf = uitq::perf;
  pf::Session s;
  pf::Commit c;
  c.t1 = 10; c.mountT = 40;
  s.commits.push_back(c);
  for (double t : {12.0, 30.0}) {
    pf::RenderCommit rc;
    rc.t = t;
    rc.walkMs = 2;
    s.renders.push_back(rc);
  }
  pf::attributeToolTime(s);
  CHECK_EQ(s.commits[0].toolMs, 2);  // the walk in the committing task, not a later one
  // A failed action takes its mark back: still in the batch it is removed, already sent it is
  // taken back in the next one; mark ids carry the process number.
  pf::setProc(3);
  pf::begin("u");
  pf::mark("scroll list");
  uint64_t focus = pf::mark("focus field");
  CHECK(focus != 0);
  pf::unmark(focus);
  pf::RenderCommit rc;
  rc.t = pf::nowMs();
  pf::Render r;
  r.type = "Row";
  rc.renders.push_back(r);
  pf::addRenders(std::move(rc));
  pf::Batch b = pf::takeBatch();
  CHECK(b.marks.size() == 1 && b.marks[0].what == "scroll list" && (b.marks[0].id >> 32) == 3);
  CHECK(b.renders.size() == 1 && b.renders[0].renders[0].type == "Row");
  pf::unmark(b.marks[0].id);
  pf::Batch b2 = pf::takeBatch();
  CHECK(b2.unmarks.size() == 1 && b2.unmarks[0] == b.marks[0].id);
  CHECK(pf::takeBatch().empty());
  pf::reset();
  pf::setProc(0);
}

TEST(a_row_a_list_clipped_away_is_offscreen_and_one_still_mounting_inside_it_is_not) {
  // Android FlatList (removeClippedSubviews): row 21 scrolled out of the list's frame has no view;
  // row 22 inside the frame has none yet either (mounting).
  std::string native = screenAt(3, nv(1, 0, 0, 400, 800, "", nv(20, 0, 0, 400, 600)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTScrollView", 20, R"({"testID":"list","removeClippedSubviews":true})", arr4(0, 0, 400, 600)),
                         fiber(1, 5, "RCTText", 21, R"({"testID":"far-row"})", arr4(0, 1400, 400, 40)),
                         fiber(1, 5, "RCTText", 22, R"({"testID":"near-row"})", arr4(0, 100, 400, 40))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  auto st = [&](const char *id) { auto n = find(*m.get("joined"), id); return n ? str(n->get("status")) : std::string("none"); };
  CHECK_EQ(st("far-row"), "offscreen");
  CHECK_EQ(st("near-row"), "not-mounted");
  // A list lower on the screen, scrolled: rows are judged against where the list is drawn.
  std::string native2 = screenAt(3, nv(1, 0, 0, 400, 800, "", nv(20, 0, 300, 400, 400)));
  std::string r2 = react({fiber(-1, 3, nullptr, 0, "null"),
                          fiber(0, 5, "RCTScrollView", 20, R"({"testID":"list","removeClippedSubviews":true})", arr4(0, 300, 400, 400)),
                          fiber(1, 5, "RCTText", 21, R"({"testID":"above"})", arr4(0, 100, 400, 40)),     // scrolled up past the list's top
                          fiber(1, 5, "RCTText", 22, R"({"testID":"inside"})", arr4(0, 350, 400, 40))});  // on screen, mounting
  Json m2 = query("measure", R"({"visibleOnly":false})", native2, r2);
  auto st2 = [&](const char *id) { auto n = find(*m2.get("joined"), id); return n ? str(n->get("status")) : std::string("none"); };
  CHECK_EQ(st2("above"), "offscreen");
  CHECK_EQ(st2("inside"), "not-mounted");
}

TEST(perf_commit_recorder_settles_at_mount_drains_releases_and_keeps_after_reload) {
  namespace pf = uitq::perf;
  static int released = 0;
  auto tree = [](int id) { return pf::Tree(new int(id), [](const void *p) { released++; delete static_cast<const int *>(p); }); };
  auto convert = [](const std::vector<pf::RawCommit> &raw) {
    std::vector<pf::Commit> out;
    for (auto &r : raw) {
      pf::Commit c;
      c.t0 = r.t0; c.t1 = r.t1; c.mountT = r.mountT; c.surface = r.surface;
      out.push_back(c);
    }
    return out;
  };
  pf::CommitRecorder rec(convert);
  auto alive = [] { return true; };
  std::vector<uintptr_t> roots;
  auto commit = [&](int surface, double t) {
    rec.willCommit(1, surface, 1, tree(1), t);
    pf::Tree root = tree(2);
    roots.push_back(reinterpret_cast<uintptr_t>(root.get()));
    rec.didCommit(1, surface, root, 3, t + 1);
  };
  released = 0;
  rec.start();
  // Commits 0 and 1 on surface 11: 0 is coalesced into 1's mount; 2 on surface 12 has no mount yet.
  commit(11, 0);
  commit(11, 10);
  commit(12, 20);
  CHECK(rec.drain(30, false, alive).empty());  // nothing settled yet
  rec.mounted(11, roots[1], 25);
  rec.mounted(11, 0xdead, 26);  // an unknown root: nothing
  auto d = rec.drain(30, false, alive);
  CHECK_EQ(d.size(), 2u);
  if (d.size() == 2) {
    CHECK_EQ(d[0].mountT, 25);
    CHECK_EQ(d[1].mountT, 25);
  }
  CHECK_EQ(released, 4);  // the two settled commits' trees, released by the drain
  CHECK_EQ(rec.pendingCommits(), 1u);
  // Never mounted (a commit that changed nothing on screen): settled without a mount after 2 s.
  CHECK(rec.drain(1000, false, alive).empty());
  auto late = rec.drain(2100, false, alive);
  CHECK(late.size() == 1 && late[0].mountT == -1);
  // A commit that failed (will without did) is released, never converted.
  released = 0;
  rec.willCommit(1, 11, 1, tree(9), 3000);
  CHECK(rec.drain(5100, false, alive).empty());
  CHECK_EQ(released, 1);
  // A did-commit after the drain removed others still finds its will (pairing by id).
  rec.willCommit(1, 11, 1, tree(9), 6000);
  commit(12, 6001);
  rec.mounted(12, roots.back(), 6005);
  CHECK_EQ(rec.drain(6010, false, alive).size(), 1u);
  rec.didCommit(1, 11, tree(8), 1, 6011);
  CHECK_EQ(rec.drain(6012, true, alive).size(), 1u);  // all: settled without a mount
  // Stop: what is left is settled by the next drain; a commit racing stop is not recorded.
  commit(11, 7000);
  rec.stop();
  released = 0;
  rec.willCommit(1, 11, 1, tree(7), 7001);
  CHECK_EQ(released, 1);  // dropped at once
  auto fin = rec.drain(7002, false, alive);
  CHECK(fin.size() == 1 && fin[0].mountT == -1);
  // A reload: what is recorded is settled and kept (never released), and still converted.
  rec.start();
  released = 0;
  commit(11, 8000);
  rec.reloaded();
  auto kept = rec.drain(8001, false, alive);
  CHECK_EQ(kept.size(), 1u);
  CHECK_EQ(released, 0);
  CHECK(rec.keptCommits() >= 1);
  // The runtime died before the drain released them: kept instead.
  commit(11, 9000);
  rec.mounted(11, roots.back(), 9001);
  size_t before = rec.keptCommits();
  rec.drain(9002, false, [] { return false; });
  CHECK_EQ(released, 0);
  CHECK_EQ(rec.keptCommits(), before + 1);
  // A new recording drops what the previous one left unsettled.
  commit(11, 9100);
  released = 0;
  rec.start();
  CHECK_EQ(released, 2);
  CHECK_EQ(rec.pendingCommits(), 0u);
}

TEST(perf_chunks_round_trip_and_assemble_across_restarts) {
  namespace pf = uitq::perf;
  auto chunk = [](uint32_t proc, uint64_t seq, double t0, double t1, double wall) {
    pf::Chunk c;
    c.session = "p-20261130-101010-abcd";
    c.tag = "budgets";
    c.proc = proc; c.seq = seq; c.t0 = t0; c.t1 = t1; c.wall = wall;
    return c;
  };
  // Process 0: starts at 1000 (its steady clock), a tap, then a scroll that failed and was taken back.
  pf::Chunk a = chunk(0, 0, 1000, 1300, 50000);
  a.begins = "start";
  a.marks = {{1100, "tap row", 1}, {1200, "scroll list", 2}};
  pf::RenderCommit rc;
  rc.t = 1110; rc.surface = 1; rc.walkMs = 0.4;
  pf::Render r;
  r.type = "Row"; r.owner = "List"; r.kind = 0; r.cause = pf::CState | pf::CParent; r.keys = {"f:onPress"}; r.hosts = {40, 41};
  r.actualMs = 1.5; r.selfMs = 0.25; r.parent = -1; r.memo = true;
  rc.renders = {r};
  a.renders = {rc};
  pf::Commit cm;
  cm.t0 = 1111; cm.t1 = 1112; cm.mountT = 1120; cm.surface = 1; cm.source = 1; cm.affected = 3; cm.cloned = 2; cm.nodes = 9;
  cm.mutations = {{16, 40, -1, "Paragraph", 1}, {4, 41, 30, "View", 0}};
  cm.touched = {40, 30}; cm.touchedContent = {40};
  a.commits = {cm};
  pf::Chunk b = chunk(0, 1, 1300, 1600, 50300);
  b.unmarks = {2};
  // Process 1 (the app restarted 3 s later): its clock restarts at 50.
  pf::Chunk c = chunk(1, 0, 50, 400, 53700);
  c.begins = "restart";
  c.marks = {{100, "tap save", (uint64_t(1) << 32) | 1}};
  pf::Chunk d = chunk(1, 2, 400, 500, 53800);  // seq 1 is missing
  d.final = true;
  d.stopT = 480;
  // Round trip through JSON text.
  pf::Chunk back = pf::chunkFromJson(Json::parse(pf::toJson(a).dump()));
  CHECK(back.session == a.session && back.proc == 0 && back.seq == 0 && back.begins == "start");
  CHECK(back.marks.size() == 2 && back.marks[1].id == 2);
  CHECK(back.renders.size() == 1 && back.renders[0].renders.size() == 1);
  if (!back.renders.empty() && !back.renders[0].renders.empty()) {
    auto &x = back.renders[0].renders[0];
    CHECK(x.type == "Row" && x.owner == "List" && x.cause == r.cause && x.keys == r.keys && x.hosts == r.hosts && x.memo && x.selfMs == 0.25 && x.actualMs == 1.5);
  }
  CHECK(back.commits.size() == 1 && back.commits[0].mutations.size() == 2 && back.commits[0].mutations[1].parent == 30 && back.commits[0].touchedContent == cm.touchedContent && back.commits[0].mountT == 1120);
  bool threw = false;
  try {
    pf::chunkFromJson(Json::parse(R"({"v":1,"proc":0,"seq":0})"));
  } catch (const std::exception &) {
    threw = true;
  }
  CHECK(threw);
  // Assembly: any order, a duplicate, the taken-back mark gone, the restart opening an interaction.
  uint64_t gaps = 0;
  pf::Session s = pf::assemble({d, c, b, a, a}, &gaps);
  CHECK_EQ(gaps, 1u);
  CHECK(!s.running);
  CHECK_EQ(s.start, 1000);
  CHECK(s.restarts.size() == 1 && s.restarts[0].reason == "restart");
  if (!s.restarts.empty()) {
    CHECK(s.restarts[0].t >= 1600 + 3050);                             // after process 0's end and the time it was gone
    CHECK(std::fabs(s.restarts[0].downMs - (53700 - 350 - 50300)) < 1);  // wall clock between them
  }
  std::vector<std::string> labels;
  for (auto &m : s.marks) labels.push_back(m.what);
  CHECK((labels == std::vector<std::string>{"tap row", "app restarted, recording resumed", "tap save"}));
  CHECK(s.stop > s.restarts[0].t && s.commits.size() == 1 && s.commits[0].mountT == 1120);
  Json rep = pf::analyze(s);
  CHECK(rep.get("restarts") && rep.get("restarts")->a.size() == 1);
  bool resumed = false;
  for (auto &iv : rep.get("interactions")->a) resumed = resumed || str(iv.get("label")) == "app restarted, recording resumed";
  CHECK(resumed);
  // A recording still running (no final chunk) ends at its last chunk.
  pf::Session live = pf::assemble({a, b});
  CHECK(live.running && live.stop == 1600);
  // A reload in the same process: no clock shift, an interaction opens.
  pf::Chunk e = chunk(0, 2, 1700, 1800, 50500);
  e.begins = "reload";
  pf::Session rl = pf::assemble({a, b, e});
  CHECK(rl.restarts.size() == 1 && rl.restarts[0].reason == "reload" && rl.restarts[0].t == 1700);
  // A reload whose old tree was torn down before the new runtime resumed: it starts at the teardown,
  // and the JS was down until the new JS rendered.
  pf::Chunk f = chunk(0, 2, 1600, 1700, 50400);
  pf::Commit td;
  td.t0 = 1650; td.t1 = 1651; td.mountT = 1660; td.source = 0;
  for (int k = 0; k < 12; k++) td.mutations.push_back({uint8_t(k % 2 ? 2 : 8), 100 + k, -1, "View", 0});
  td.mutations.push_back({16, 1, -1, "RootView", 2});  // iOS updates the root in the same commit
  f.commits = {td};
  pf::Chunk g = chunk(0, 3, 1700, 2400, 51100);
  g.begins = "reload";
  g.beganT = 1900;
  pf::RenderCommit nr;
  nr.t = 2300;
  pf::Render nrr;
  nrr.type = "Home"; nrr.cause = pf::CMount;
  nr.renders = {nrr};
  g.renders = {nr};
  pf::RenderCommit unmount;  // the old JS's own unmount, right after the teardown
  unmount.t = 1660;
  unmount.renders = {nrr};
  f.renders = {unmount};
  pf::Session tr = pf::assemble({a, b, f, g});
  CHECK(tr.restarts.size() == 1);
  if (!tr.restarts.empty()) {
    CHECK(tr.restarts[0].t < 1650 && tr.restarts[0].t > 1649);
    CHECK(std::fabs(tr.restarts[0].downMs - 650) < 1);
  }
  CHECK(pf::chunkFromJson(Json::parse(pf::toJson(g).dump())).beganT == 1900);
}

TEST(perf_spool_writes_sends_oldest_first_and_deletes_on_ack) {
  namespace pf = uitq::perf;
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / ("uitq-spool-test-" + std::to_string(::getpid()));
  std::error_code ec;
  fs::remove_all(dir, ec);
  pf::Spool sp;
  CHECK(sp.configure(dir.string()));
  auto chunk = [](const char *session, uint32_t proc, uint64_t seq) {
    pf::Chunk c;
    c.session = session; c.proc = proc; c.seq = seq; c.t0 = 1; c.t1 = 2;
    return c;
  };
  CHECK(sp.write(chunk("p-b", 0, 1)));
  CHECK(sp.write(chunk("p-b", 0, 0)));
  CHECK(sp.write(chunk("p-a", 2, 10)));
  CHECK_EQ(sp.pending(), 3u);
  std::string body;
  CHECK(sp.next(10, &body));
  CHECK_EQ(pf::chunkFromJson(Json::parse(body)).session, "p-a");  // the older session first
  CHECK(!sp.next(10, &body));  // one in flight at a time
  sp.resend();
  CHECK(sp.next(10, &body));   // the same one again after a lost connection
  CHECK_EQ(pf::chunkFromJson(Json::parse(body)).session, "p-a");
  // Sent, but never acknowledged (the server could not store it): sent again after the ack timeout.
  sp.setAckTimeout(50);
  CHECK(!sp.next(10, &body));
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  CHECK(sp.next(10, &body));
  CHECK_EQ(pf::chunkFromJson(Json::parse(body)).session, "p-a");
  sp.setAckTimeout(15000);
  sp.ack("p-a", 2, 10);
  CHECK_EQ(sp.pending(), 2u);
  CHECK(sp.next(10, &body));
  pf::Chunk n = pf::chunkFromJson(Json::parse(body));
  CHECK(n.session == "p-b" && n.seq == 0);
  // A later process finds what was not acknowledged; a partial write is removed.
  { std::ofstream(dir / "c-x.json.tmp") << "{"; }
  pf::Spool again;
  CHECK(again.configure(dir.string()));
  CHECK_EQ(again.pending(), 2u);
  CHECK(!fs::exists(dir / "c-x.json.tmp"));
  // The running recording's state survives; cleared at stop.
  CHECK(!again.readState());
  CHECK(again.writeState({"p-b", "budgets", 3, 0}));
  auto st = again.readState();
  CHECK(st && st->session == "p-b" && st->tag == "budgets" && st->proc == 3 && st->wall > 0);
  again.clearState();
  CHECK(!again.readState());
  // An ack for a chunk not in flight still deletes it; unknown acks are harmless.
  again.ack("p-b", 0, 1);
  again.ack("nope", 0, 0);
  CHECK_EQ(again.pending(), 1u);
  fs::remove_all(dir, ec);
}

TEST(perf_settling_at_mount_matches_the_batch_join_on_random_sequences) {
  // The incremental settle gives every commit the mount of the first commit at or after it on its
  // surface whose root was mounted after it committed (the old batch join), over random sequences.
  namespace pf = uitq::perf;
  std::mt19937 rng(7);
  for (int round = 0; round < 300; round++) {
    std::vector<std::pair<int, uintptr_t>> commits;  // surface, root
    struct Ev { bool mount; int surface; size_t commit; double t; };
    std::vector<pf::Tree> trees;
    pf::CommitRecorder rec([](const std::vector<pf::RawCommit> &raw) {
      std::vector<pf::Commit> out;
      for (auto &r : raw) {
        pf::Commit c;
        c.t0 = r.t0; c.t1 = r.t1; c.mountT = r.mountT; c.surface = r.surface;
        out.push_back(c);
      }
      return out;
    });
    rec.start();
    std::vector<double> expected;
    std::vector<int> surfaceOf;
    std::vector<double> t1s;
    std::vector<bool> mountedRoot;
    std::vector<double> mountAt;
    double t = 0;
    int n = 2 + int(rng() % 12);
    for (int i = 0; i < n; i++) {
      int surface = 1 + int(rng() % 2);
      pf::Tree root(new int(i), [](const void *p) { delete static_cast<const int *>(p); });
      trees.push_back(root);
      rec.willCommit(1, surface, 1, nullptr, t);
      rec.didCommit(1, surface, root, 1, t + 1);
      surfaceOf.push_back(surface);
      t1s.push_back(t + 1);
      t += 2;
      bool mount = rng() % 3 == 0;
      mountedRoot.push_back(mount);
      mountAt.push_back(mount ? t : -1);
      if (mount) rec.mounted(surface, reinterpret_cast<uintptr_t>(root.get()), t);
      t += 1;
    }
    for (int i = 0; i < n; i++) {
      double m = -1;
      for (int j = i; j < n; j++) {
        if (surfaceOf[j] == surfaceOf[i] && mountedRoot[j]) {
          m = mountAt[j];
          break;
        }
      }
      expected.push_back(m);
    }
    auto got = rec.drain(t + 10, true, [] { return true; });
    CHECK_EQ(got.size(), size_t(n));
    std::sort(got.begin(), got.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
    for (int i = 0; i < n && i < int(got.size()); i++) {
      if (got[i].mountT != expected[i]) {
        CHECK_EQ(got[i].mountT, expected[i]);
        return;
      }
    }
  }
}

TEST(perf_nodes_leaves_react_natives_own_views_and_hidden_screens_out) {
  // A ScrollView's content container (collapsable={false}, set by ScrollView itself) is not advice;
  // the Views of a screen under a pushed one are not counted as this screen's or as flattened.
  std::string native = screenAt(3, nv(1, 0, 0, 400, 800, "", nv(20, 0, 0, 400, 800, "", nv(21, 0, 0, 400, 800, "", nv(22, 0, 0, 400, 50)))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTScrollView", 20, R"({"testID":"list"})", arr4(0, 0, 400, 800)),
                         fiber(1, 0, "ScrollView", 0, "null"),
                         fiber(2, 5, "RCTScrollContentView", 21, R"({"collapsable":false})", arr4(0, 0, 400, 800)),
                         fiber(3, 5, "RCTView", 22, R"({"style":{"backgroundColor":"red"}})", arr4(0, 0, 400, 50)),
                         fiber(0, 5, "RNSScreen", 30, R"({"testID":"home"})", arr4(0, 0, 400, 800)),  // under the pushed one: no view
                         fiber(5, 5, "RCTView", 31, R"({"style":{"padding":2}})", arr4(0, 0, 400, 100)),
                         fiber(6, 5, "RCTView", 32, R"({"testID":"home-title"})", arr4(0, 0, 400, 40))});
  Json m = query("perfnodes", "{}", native, r);
  CHECK(m.get("removable") && m.get("removable")->a.empty());
  CHECK(num(m.get("notShown")) >= 1);
  CHECK_EQ(num(m.get("viewsFlattened")), 0);
  const Json *reasons = m.get("reasons");
  CHECK(reasons && !reasons->a.empty());
}

TEST(perf_analysis_keeps_an_animations_tail_with_its_interaction_and_skips_library_subjects) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 2000;
  s.marks = {{100, "swipe month", 1}, {500, "scroll list", 2}};
  // The swipe's animation commits (native, not React) every 16 ms until 520 ms, past the scroll's mark.
  for (double t = 120; t <= 520; t += 16) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 20; c.source = 0;
    c.mutations = {{16, 9, -1, "View", 1}};
    s.commits.push_back(c);
  }
  // A navigation library component changing its state and rendering 12 others, none changed.
  pf::RenderCommit rc;
  rc.t = 150;
  pf::Render nav;
  nav.type = "SceneView"; nav.cause = pf::CState; nav.hosts = {1};
  rc.renders.push_back(nav);
  for (int k = 0; k < 12; k++) {
    pf::Render r;
    r.type = "Row" + std::to_string(k); r.cause = pf::CParent; r.parent = 0; r.hosts = {50 + k};
    rc.renders.push_back(r);
  }
  s.renders.push_back(rc);
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(str(iv->a[1].get("label")), "scroll list");
    CHECK_EQ(num(iv->a[1].get("commits")), 0);  // the animation's tail stayed with the swipe
  }
  for (auto &f : a.get("findings")->a) {
    CHECK(str(f.get("rule")) != "slow-commit");     // 21 ms to screen is not slow
    CHECK(str(f.get("message")).find("SceneView") == std::string::npos);  // not the app's to change
  }
}

TEST(perf_attribution_ends_an_animation_at_the_next_actions_own_work) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 3000;
  s.marks = {{100, "tap details", 1}, {1000, "swipe month", 2}, {2000, "idle", 3}};
  // The tap's row animations run until 1300 (native commits every 16 ms), past the swipe's mark.
  for (double t = 120; t <= 1300; t += 16) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 10; c.source = 0;
    c.mutations = {{16, 9, -1, "View", 1}};
    s.commits.push_back(c);
  }
  auto react = [&](double t, std::vector<std::string> origins, pf::Render r, std::vector<pf::Mutation> muts) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 2; c.mountT = t + 10; c.source = 1; c.mutations = std::move(muts);
    s.commits.push_back(c);
    pf::RenderCommit rc;
    rc.t = t + 3; rc.origins = std::move(origins); rc.renders = {std::move(r)};
    s.renders.push_back(rc);
  };
  // The swipe's own month swap, 5 ms after an animation frame of the tap.
  pf::Render month;
  month.type = "MonthCard"; month.cause = pf::CMount;
  std::vector<pf::Mutation> creates;
  for (int k = 0; k < 5; k++) creates.push_back({1, 200 + k, -1, "View", 0});
  react(1013, {"BudgetsScreen"}, month, creates);
  // The swipe's ring pushes its final values back to React 0.5 s after its animation, past "idle".
  pf::Render circle;
  circle.type = "Circle"; circle.cause = pf::CProps; circle.keys = {"p:strokeDasharray"}; circle.hosts = {300};
  react(2400, {"AnimatedComponent(Circle)"}, circle, {{16, 300, -1, "RNSVGCircle", 1}});
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 3);
  if (iv && iv->a.size() == 3) {
    const Json *swipe = iv->a[1].get("mutations");
    CHECK(swipe && num(swipe->get("create")) == 5);           // the swap is the swipe's
    CHECK(!iv->a[0].get("mutations")->get("create"));
    CHECK_EQ(num(iv->a[1].get("renders")), 2);                  // the month card and the late ring render
    CHECK_EQ(num(iv->a[2].get("commits")), 0);                  // nothing is the idle mark's
  }
}

TEST(perf_attribution_late_pushes_and_native_only_actions) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 3000;
  s.marks = {{100, "swipe", 1}, {1000, "scroll", 2}, {1500, "swipe again", 3}};
  auto frame = [&](double t) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 8; c.source = 0;
    c.mutations = {{16, 9, -1, "View", 1}};
    s.commits.push_back(c);
  };
  for (double t = 110; t <= 600; t += 16) frame(t);
  // Reanimated pushes the swipe's values into React after the scroll began: only React Native's own
  // components rendered, so the render record is empty, but its origins say who started it.
  pf::Commit push;
  push.t0 = 1480; push.t1 = 1481; push.mountT = 1490; push.source = 1;
  push.mutations = {{16, 300, -1, "RNSVGCircle", 1}};
  s.commits.push_back(push);
  pf::RenderCommit pr;
  pr.t = 1482; pr.origins = {"AnimatedComponent(View)", "AnimatedComponent(TextInput)"};
  s.renders.push_back(pr);
  // The next swipe's own native gesture frames start 30 ms after that lone push.
  for (double t = 1510; t <= 1800; t += 16) frame(t);
  // A drag on another view after "swipe again": the gesture drives its animation through React
  // (an animation wrapper's commits every 16 ms from 2100): a run, the new action's own.
  s.marks.push_back({2050, "drag", 4});
  for (double t = 2100; t <= 2300; t += 16) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 8; c.source = 1;
    c.mutations = {{16, 400, -1, "View", 1}};
    s.commits.push_back(c);
    pf::RenderCommit r;
    r.t = t + 2; r.origins = {"AnimatedComponent(View)"};
    s.renders.push_back(r);
  }
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  std::sort(s.renders.begin(), s.renders.end(), [](const pf::RenderCommit &a, const pf::RenderCommit &b) { return a.t < b.t; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 4);
  if (iv && iv->a.size() == 4) {
    CHECK_EQ(num(iv->a[3].get("commits")), 13);      // the drag's animation run
    CHECK_EQ(num(iv->a[0].get("commits")), 31 + 1);  // its frames and the late push
    CHECK_EQ(num(iv->a[1].get("commits")), 0);
    CHECK_EQ(num(iv->a[2].get("commits")), 19);      // all of its own frames
  }
}

TEST(perf_attribution_splits_two_animations_running_at_once_by_their_views) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 2000;
  s.marks = {{100, "tap", 1}, {500, "swipe", 2}};
  auto frame = [&](double t, int tag) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 8; c.source = 0;
    c.mutations = {{16, tag, -1, "View", 1}};
    s.commits.push_back(c);
  };
  for (double t = 110; t <= 900; t += 16) frame(t, 7);     // the tap's row animation, past the swipe's mark
  for (double t = 540; t <= 900; t += 16) frame(t + 3, 9); // the swipe's gesture frames, between them
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 50);  // all of the row animation's frames
    CHECK_EQ(num(iv->a[1].get("commits")), 23);  // all of the swipe's
  }
}

TEST(perf_attribution_keeps_a_just_started_animation_and_shares_frames_carrying_both) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1100;
  s.marks = {{100, "swipe", 1}, {500, "tap", 2}};
  auto frame = [&](double t, std::vector<int> tags) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 8; c.source = 0;
    for (int tag : tags) c.mutations.push_back({16, tag, -1, "View", 1});
    s.commits.push_back(c);
  };
  for (double t = 110; t <= 318; t += 16) frame(t, {5});  // the swipe's drag
  frame(480, {5, 6});  // its row animation starts, one frame before the tap
  frame(512, {6});
  for (double t : {520.0, 540.0}) {  // the tap's React commits keep the threads busy
    pf::Commit c;
    c.t0 = t; c.t1 = t + 2; c.mountT = t + 10; c.source = 1;
    c.mutations = {{16, 100, -1, "View", 1}};
    s.commits.push_back(c);
  }
  for (double t = 572; t <= 892; t += 16) frame(t, t >= 604 ? std::vector<int>{6, 100} : std::vector<int>{6});  // both animations in one commit
  for (double t = 908; t <= 1000; t += 16) frame(t, {100});  // the sheet alone
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 37);  // its drag, the row animation's start and all of its frames
    CHECK_EQ(num(iv->a[1].get("commits")), 27);  // its commits, the shared frames and the sheet's own
    CHECK_EQ(num(iv->a[0].get("sharedCommits")), 19);
    CHECK_EQ(num(iv->a[1].get("sharedCommits")), 19);
    CHECK_EQ(num(iv->a[0].get("mutations")->get("update")), 38);  // each counts the updates of its own views
    CHECK_EQ(num(iv->a[1].get("mutations")->get("update")), 27);
  }
}

TEST(perf_attribution_gives_a_new_gesture_the_views_an_earlier_animation_left) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "swipe", 1}, {600, "swipe", 2}};
  auto frame = [&](double t, std::vector<int> tags) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 8; c.source = 0;
    for (int tag : tags) c.mutations.push_back({16, tag, -1, "View", 1});
    s.commits.push_back(c);
  };
  for (double t = 110; t <= 302; t += 16) frame(t, {1, 2});  // the first drag moves the cards
  pf::Commit swap;
  swap.t0 = 310; swap.t1 = 312; swap.mountT = 330; swap.source = 1;
  swap.mutations = {{16, 1, -1, "View", 1}};
  s.commits.push_back(swap);
  frame(400, {1, 2, 3});                                    // the cards set, the rows start
  for (double t = 416; t <= 896; t += 16) frame(t, {3});    // the rows animate on, past the second mark
  for (double t = 645; t <= 805; t += 16) frame(t, {1, 2}); // the second drag moves the cards again
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 46);
    CHECK_EQ(num(iv->a[1].get("commits")), 11);
  }
}

TEST(perf_wire_counts_a_chunk_lost_on_the_device_once) {
  namespace pf = uitq::perf;
  auto chunk = [](uint64_t seq, uint64_t dropped) {
    pf::Chunk c;
    c.session = "p-1"; c.tag = "t"; c.proc = 0; c.seq = seq; c.t0 = double(seq) * 300; c.t1 = c.t0 + 300; c.wall = 1e12 + c.t1;
    c.dropped = dropped;
    return c;
  };
  uint64_t gaps = 99;
  pf::assemble({chunk(0, 0), chunk(2, 1)}, &gaps);  // seq 1 could not be stored: said by seq 2
  CHECK_EQ(gaps, 1u);
  pf::assemble({chunk(0, 0), chunk(2, 0)}, &gaps);  // seq 1 lost on the way
  CHECK_EQ(gaps, 1u);
  pf::assemble({chunk(0, 0), chunk(1, 0), chunk(4, 2)}, &gaps);  // 2 and 3 not stored
  CHECK_EQ(gaps, 2u);
}

TEST(perf_wire_carries_the_names_of_the_views_on_screen) {
  namespace pf = uitq::perf;
  pf::Chunk c;
  c.session = "p-1"; c.tag = "t"; c.proc = 0; c.seq = 0; c.t0 = 0; c.t1 = 300; c.wall = 1e12;
  c.names = {{"MonthCard", {20, 21}}, {"App", {10}}};
  pf::Chunk back = pf::chunkFromJson(Json::parse(pf::toJson(c).dump()));
  CHECK(back.names == c.names);
  CHECK(back.renders.empty());  // a key of their own: never renders
  {  // LogBox's surface flag survives the wire
    pf::Chunk d = c;
    pf::RenderCommit rc;
    rc.t = 5; rc.surface = 21; rc.dev = true;
    pf::RenderCommit only;
    only.devOnly = true;
    only.devTags = {900, 901};
    d.renders = {rc, pf::RenderCommit{}, only};
    pf::Chunk db = pf::chunkFromJson(Json::parse(pf::toJson(d).dump()));
    CHECK(db.renders.size() == 3 && db.renders[0].dev && !db.renders[1].dev && db.renders[2].devOnly && !db.renders[0].devOnly);
    CHECK(db.renders.size() == 3 && db.renders[2].devTags == std::vector<int>({900, 901}) && db.renders[0].devTags.empty());
  }
  // After a restart the new process's snapshot wins (tags are reused).
  pf::Chunk r = c;
  r.proc = 1; r.seq = 0; r.wall = 1e12 + 2000;
  r.names = {{"Settings", {21}}};
  pf::Session s = pf::assemble({c, r});
  CHECK_EQ(s.names.size(), 3u);
  CHECK(s.names[20] == "MonthCard" && s.names[21] == "Settings" && s.names[10] == "App");
  // Malformed entries are skipped.
  Json j = Json::parse(R"({"v":1,"session":"p-1","tag":"t","proc":0,"seq":0,"t0":0,"t1":5,"wall":1,"marks":[],"unmarks":[],"renders":[],"commits":[],
    "names":[["A",[1,2]],["B"],[3,[4]],["",[5]],"x"]})");
  CHECK((pf::chunkFromJson(j).names == pf::ViewNames{{"A", {1, 2}}}));
}

TEST(perf_wire_drops_render_parents_out_of_range) {
  namespace pf = uitq::perf;
  // A corrupt or version-skewed chunk: parents that point past the list, at themselves or forward.
  Json j = Json::parse(R"({"v":1,"session":"p-1","tag":"t","proc":0,"seq":0,"t0":0,"t1":500,"wall":1,
    "marks":[[100,"tap",1]],"unmarks":[],"commits":[],
    "renders":[{"t":200,"r":[{"y":"App","k":0,"c":4,"h":[1]},{"y":"Row","k":0,"c":16,"u":99,"h":[2]},{"y":"Cell","k":0,"c":16,"u":2,"h":[3]},{"y":"Leaf","k":0,"c":16,"u":-7,"h":[4]}]}]})");
  pf::Chunk c = pf::chunkFromJson(j);
  const auto &rs = c.renders[0].renders;
  CHECK_EQ(rs[1].parent, -1);
  CHECK_EQ(rs[2].parent, -1);
  CHECK_EQ(rs[3].parent, -1);
  pf::Session s = pf::assemble({c});
  Json a = pf::analyze(s);  // under ASan: no read out of bounds
  CHECK(a.get("interactions") != nullptr);
}

TEST(perf_memo_candidate_counts_each_view_once) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "type", 1}};
  for (int k = 0; k < 2; k++) {  // one Banner (2 views, 3 components inside) rendered twice by its parent
    pf::RenderCommit rc;
    rc.t = 200 + k * 50;
    pf::Render parent;
    parent.type = "Form"; parent.cause = pf::CState; parent.hosts = {1};
    rc.renders.push_back(parent);
    pf::Render h;
    h.type = "Banner"; h.owner = "Form"; h.cause = pf::CParent; h.parent = 0; h.hosts = {10, 11};
    rc.renders.push_back(h);
    for (int i = 0; i < 3; i++) {
      pf::Render icon;
      icon.type = "Icon"; icon.owner = "Banner"; icon.cause = pf::CParent; icon.parent = 1; icon.hosts = {12 + i};
      rc.renders.push_back(icon);
    }
    s.renders.push_back(rc);
  }
  Json a = pf::analyze(s);
  bool found = false;
  for (auto &f : a.get("findings")->a) {
    if (str(f.get("rule")) != "memo-candidate" || str(f.get("message")).rfind("Banner", 0) != 0) continue;
    found = true;
    CHECK(str(f.get("message")).find("none of its 2 views changed") != std::string::npos);
  }
  CHECK(found);
}

TEST(perf_per_commit_findings_are_one_per_interaction_with_their_count) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 3000;
  s.marks = {{100, "expand", 1}, {1500, "expand", 2}};
  for (double base : {110.0, 1510.0}) {
    for (int k = 0; k < 60; k++) {  // an animated height: every frame lays 150 nodes out again
      pf::Commit c;
      c.t0 = base + k * 16; c.t1 = c.t0 + 1; c.mountT = c.t0 + 6; c.source = 0; c.affected = 150 + k;
      c.mutations = {{16, 9, -1, "View", 3}};
      s.commits.push_back(c);
    }
  }
  for (int k = 0; k < 10; k++) {  // and React commits slow to reach the screen
    pf::Commit c;
    c.t0 = 1200 + k * 20; c.t1 = c.t0 + 2; c.mountT = c.t0 + 40 + k; c.source = 1;
    c.mutations = {{16, 3, -1, "View", 1}};
    s.commits.push_back(c);
  }
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  int thrash = 0, slow = 0;
  for (auto &f : a.get("findings")->a) {
    std::string rule = str(f.get("rule")), msg = str(f.get("message"));
    if (rule == "layout-thrash") {
      thrash++;
      CHECK(msg.find("laid out 209 existing nodes") != std::string::npos);  // the worst
      CHECK(msg.find("The worst of 60 such commits during expand.") != std::string::npos);
      CHECK(num(f.get("interactions")) == 2);  // the same views in both: said once
    }
    if (rule == "slow-commit") {
      slow++;
      CHECK(msg.find("The worst of 10 such commits") != std::string::npos);
      CHECK(num(f.get("evidence")->get("commits")) == 10);
    }
  }
  CHECK_EQ(thrash, 1);
  CHECK_EQ(slow, 1);
}

TEST(perf_attribution_renders_without_a_commit_of_their_own_are_the_new_actions) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1400;
  s.marks = {{100, "tap a", 1}, {1000, "tap b", 2}};
  auto anim = [&](double t) {  // tap a's animation, pushed to React through an animation wrapper
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 5; c.source = 1;
    c.mutations = {{16, 7, -1, "View", 1}};
    s.commits.push_back(c);
    pf::RenderCommit rc;
    rc.t = t + 1.5;
    rc.origins = {"AnimatedComponent(View)"};
    s.renders.push_back(rc);
  };
  for (double t = 110; t <= 1200; t += 16) anim(t);
  // tap b sets state three times: List and 12 Rows render the same output, so no Fabric commit.
  for (double t : {1005.0, 1021.0, 1037.0}) {
    pf::RenderCommit rc;
    rc.t = t;
    rc.origins = {"List"};
    pf::Render list;
    list.type = "List"; list.cause = pf::CState; list.hosts = {1};
    rc.renders.push_back(list);
    for (int k = 0; k < 12; k++) {
      pf::Render r;
      r.type = "Row"; r.cause = pf::CParent; r.parent = 0; r.hosts = {100 + k};
      rc.renders.push_back(r);
    }
    s.renders.push_back(rc);
  }
  std::sort(s.renders.begin(), s.renders.end(), [](const pf::RenderCommit &a, const pf::RenderCommit &b) { return a.t < b.t; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) CHECK_EQ(num(iv->a[1].get("renders")), 39);
  for (auto &f : a.get("findings")->a) CHECK(str(f.get("message")).find("during tap a") == std::string::npos || str(f.get("rule")) == "slow-commit");
}

TEST(perf_attribution_a_late_render_record_stays_with_its_commit) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "swipe", 1}, {500, "idle", 2}};
  for (double t = 110; t <= 400; t += 16) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    c.mutations = {{16, 5, -1, "View", 1}};
    s.commits.push_back(c);
  }
  pf::Commit push;  // the animation's final values pushed to React, after the next mark
  push.t0 = 520; push.t1 = 522; push.mountT = 530; push.source = 1;
  push.mutations = {{16, 5, -1, "View", 1}};
  s.commits.push_back(push);
  pf::RenderCommit rc;  // its render record, 65 ms later (a busy JS thread)
  rc.t = 585;
  rc.origins = {"AnimatedComponent(View)"};
  pf::Render card;
  card.type = "Card"; card.cause = pf::CParent; card.hosts = {5};
  rc.renders.push_back(card);
  s.renders.push_back(rc);
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[1].get("commits")), 0);  // idle got nothing: the push and its record are the swipe's
    CHECK_EQ(num(iv->a[1].get("renders")), 0);
    CHECK_EQ(num(iv->a[0].get("commits")), 20);
  }
  // The same with an app component's record 65 ms after its commit: paired, so the swipe's.
  pf::Session t2;
  t2.start = 0;
  t2.stop = 1000;
  t2.marks = {{100, "swipe", 1}, {500, "idle", 2}};
  pf::Commit own;
  own.t0 = 480; own.t1 = 482; own.mountT = 490; own.source = 1;
  own.mutations = {{16, 5, -1, "View", 1}};
  t2.commits.push_back(own);
  pf::RenderCommit late;
  late.t = 545;
  late.origins = {"Card"};
  pf::Render cardOnly;
  cardOnly.type = "Card"; cardOnly.cause = pf::CState; cardOnly.hosts = {5};
  late.renders.push_back(cardOnly);
  t2.renders.push_back(late);
  Json b = pf::analyze(t2);
  const Json *iv2 = b.get("interactions");
  CHECK(iv2 && iv2->a.size() == 2);
  if (iv2 && iv2->a.size() == 2) {
    CHECK_EQ(num(iv2->a[0].get("renders")), 1);
    CHECK_EQ(num(iv2->a[1].get("renders")), 0);
  }
}

TEST(perf_attribution_an_animation_wrapper_rendering_alone_does_not_open_the_next_action) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "tap a", 1}, {600, "tap b", 2}};
  for (double t = 110; t <= 590; t += 16) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    c.mutations = {{16, 5, -1, "View", 1}};
    s.commits.push_back(c);
  }
  pf::RenderCommit wrapper;  // after b's mark: an AnimatedComponent rendering again, no commit
  wrapper.t = 612;
  wrapper.origins = {"AnimatedComponent(View)"};
  s.renders.push_back(wrapper);
  pf::Commit push;  // a's final values pushed to React
  push.t0 = 700; push.t1 = 702; push.mountT = 710; push.source = 1;
  push.mutations = {{16, 5, -1, "View", 1}};
  s.commits.push_back(push);
  pf::RenderCommit rec;
  rec.t = 703;
  rec.origins = {"AnimatedComponent(View)"};
  s.renders.push_back(rec);
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) CHECK_EQ(num(iv->a[1].get("commits")), 0);
}

TEST(perf_attribution_a_spring_restarted_on_the_same_view_is_the_new_actions) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 800;
  s.marks = {{100, "tap a", 1}, {400, "tap b", 2}};
  auto frame = [&](double t, float move) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    c.mutations = {{16, 5, -1, "View", 1, move}};
    s.commits.push_back(c);
  };
  for (double t = 110; t <= 398; t += 16) frame(t, 0.05f);  // a's spring, settling below a pixel
  pf::Commit react;
  react.t0 = 420; react.t1 = 422; react.mountT = 430; react.source = 1;
  react.mutations = {{16, 9, -1, "View", 1}};
  s.commits.push_back(react);
  for (double t = 436; t <= 692; t += 16) frame(t, 3.0f);   // b sends the same view off again
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 19);
    CHECK_EQ(num(iv->a[1].get("commits")), 18);
  }
}

TEST(perf_attribution_an_animation_reversed_mid_flight_is_the_new_actions) {
  namespace pf = uitq::perf;
  auto session = [](bool abrupt) {
    pf::Session s;
    s.start = 0;
    s.stop = 800;
    s.marks = {{100, "tap a", 1}, {400, "tap b", 2}};
    auto frame = [&](double t, float dx) {
      pf::Commit c;
      c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
      pf::Mutation m{16, 5, -1, "View", 1, std::fabs(dx)};
      m.dx = dx;
      c.mutations = {m};
      s.commits.push_back(c);
    };
    for (double t = 110; t <= 398; t += 16) frame(t, 6.0f);  // a slides the view right
    pf::Commit react;  // b's React commit
    react.t0 = 420; react.t1 = 422; react.mountT = 430; react.source = 1;
    react.mutations = {{16, 9, -1, "View", 1}};
    s.commits.push_back(react);
    if (abrupt) {
      // Reanimated's push to React between them: the view updated, its move not measured.
      pf::Commit push;
      push.t0 = 425; push.t1 = 426; push.mountT = 432; push.source = 0;
      push.mutations = {{16, 5, -1, "View", 1}, {16, 6, -1, "View", 1, 30.0f}};
      s.commits.push_back(push);
      for (double t = 436; t <= 484; t += 16) frame(t, -6.0f);  // b sends it back at once
      pf::Commit push2;  // Reanimated pushes b's values to React, soon after the first push
      push2.t0 = 500; push2.t1 = 501; push2.mountT = 506; push2.source = 0;
      push2.mutations = {{16, 5, -1, "View", 1}};
      s.commits.push_back(push2);
      for (double t = 516; t <= 692; t += 16) frame(t, 2.0f);  // b's spring swings back (a's direction)
    } else {
      // a spring of a turning around by itself: it slows, passes near zero, comes back
      float steps[] = {4, 2, 0.5f, -0.5f, -2, -4, -6, -6, -6, -6, -6, -6, -6, -6, -6, -6, -6};
      double t = 436;
      for (float d : steps) { frame(t, d); t += 16; }
    }
    return pf::analyze(s);
  };
  Json a = session(true);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) CHECK(num(iv->a[1].get("commits")) >= 17);  // its React commit, its push and its 16 frames
  Json b = session(false);
  const Json *iv2 = b.get("interactions");
  CHECK(iv2 && iv2->a.size() == 2);
  if (iv2 && iv2->a.size() == 2) CHECK_EQ(num(iv2->a[1].get("commits")), 1);  // only its React commit
}

TEST(perf_findings_name_a_view_no_component_reported_by_the_view_around_it) {
  // An animated icon wrapper inside a card: its component never rendered while recording, only its
  // wrapper pushed new props. Named by the card around it, not as a bare View.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "tap", 1}};
  pf::RenderCommit rc;
  rc.t = 50;
  pf::Render card;
  card.type = "Card"; card.cause = pf::CMount; card.hosts = {1};
  rc.renders.push_back(card);
  s.renders.push_back(rc);
  pf::Commit mount;
  mount.t0 = 45; mount.t1 = 46; mount.mountT = 52; mount.source = 1;
  mount.mutations = {{1, 5, -1, "View", 0}, {4, 5, 1, "View", 0}};
  s.commits.push_back(mount);
  pf::Commit c;
  c.t0 = 200; c.t1 = 202; c.mountT = 210; c.source = 1; c.affected = 150;
  c.mutations = {{16, 5, -1, "View", 1}};
  s.commits.push_back(c);
  Json a = pf::analyze(s);
  bool found = false;
  for (auto &f : a.get("findings")->a) {
    if (str(f.get("rule")) != "layout-thrash") continue;
    found = true;
    CHECK(str(f.get("message")).find("View inside Card ×1") != std::string::npos);
  }
  CHECK(found);
}

TEST(perf_findings_seen_at_launch_are_said_with_an_actions_example) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{300, "swipe", 1}};
  auto bar = [&](double t, size_t affected) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 8; c.source = 0; c.affected = affected;
    c.mutations = {{16, 50, -1, "View", 3, 4.0f}};
    s.commits.push_back(c);
  };
  bar(50, 140);   // the launch animation
  bar(400, 170);  // the swipe's
  Json a = pf::analyze(s);
  bool found = false;
  for (auto &f : a.get("findings")->a) {
    if (str(f.get("rule")) != "layout-thrash") continue;
    found = true;
    std::string msg = str(f.get("message"));
    CHECK(msg.find("one commit during swipe laid out 170") != std::string::npos);
    CHECK(msg.find("during before") == std::string::npos);
  }
  CHECK(found);
  s.commits.pop_back();  // only at launch
  Json b = pf::analyze(s);
  for (auto &f : b.get("findings")->a) {
    if (str(f.get("rule")) == "layout-thrash") CHECK(str(f.get("message")).find("one commit before the first action laid out") != std::string::npos);
  }
}

TEST(perf_attribution_a_render_begun_before_an_action_is_not_its_work) {
  // On a slow device swipe a's month render takes 600 ms and commits after swipe b's mark: a's work.
  // b's own render (begun after its mark) is b's. Across a reload, nothing carries over.
  namespace pf = uitq::perf;
  auto session = [](bool reload) {
    pf::Session s;
    s.start = 0;
    s.stop = 3000;
    s.marks = {{100, "swipe a", 1}, {700, reload ? "app reloaded" : "swipe b", reload ? 0u : 2u}};
    auto react = [&](double t, double took, const std::string &type) {
      pf::Commit c;
      c.t0 = t; c.t1 = t + 2; c.mountT = t + 10; c.source = 1;
      c.mutations = {{1, int(t), -1, "View", 0}};
      s.commits.push_back(c);
      pf::RenderCommit rc;
      rc.t = t + 3;
      pf::Render r;
      r.type = type; r.cause = pf::CState; r.actualMs = took; r.hosts = {1};
      rc.renders.push_back(r);
      s.renders.push_back(rc);
    };
    react(1000, 600, "MonthA");  // began at 400
    react(1500, 300, "MonthB");  // began at 1200
    return pf::analyze(s);
  };
  Json a = session(false);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 1);
    CHECK_EQ(num(iv->a[1].get("commits")), 1);
    CHECK_EQ(num(iv->a[0].get("renders")), 1);
  }
  Json b = session(true);
  const Json *iv2 = b.get("interactions");
  CHECK(iv2 && iv2->a.size() == 2);
  if (iv2 && iv2->a.size() == 2) CHECK_EQ(num(iv2->a[1].get("commits")), 2);
}

TEST(perf_attribution_a_height_reversed_mid_flight_is_the_new_actions) {
  // tap a opens a row's details: the row and the rows below grow (their size changes, not their
  // position), one view below slides down. 300 ms in, tap b closes them: every view turns back.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 900;
  s.marks = {{100, "tap a", 1}, {400, "tap b", 2}};
  auto frame = [&](double t, float d) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    for (int tag = 10; tag < 16; tag++) {
      pf::Mutation m{16, tag, -1, "View", 1, std::fabs(d)};
      m.dh = d;
      c.mutations.push_back(m);
    }
    pf::Mutation slide{16, 20, -1, "View", 1, std::fabs(d)};
    slide.dy = d;
    c.mutations.push_back(slide);
    s.commits.push_back(c);
  };
  for (double t = 150; t <= 390; t += 16) frame(t, 4.0f);  // a: 16 frames opening
  pf::Commit react;  // b's React commit
  react.t0 = 405; react.t1 = 407; react.mountT = 412; react.source = 1;
  react.mutations = {{16, 9, -1, "View", 1}};
  s.commits.push_back(react);
  for (double t = 418; t <= 642; t += 16) frame(t, -4.0f);  // b: 15 frames closing
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 16);
    CHECK_EQ(num(iv->a[1].get("commits")), 16);
    CHECK(!iv->a[1].get("sharedCommits") || num(iv->a[1].get("sharedCommits")) == 0);
  }
}

TEST(perf_attribution_an_eased_close_right_after_the_actions_commit_is_its_own) {
  // tap a opens details: the rows grow, decelerating to a stop; a list view and a fading row change
  // by tiny amounts with them. tap b's React commit closes them: the close starts at rest (-0.6, then
  // faster), the tiny ones turn too. All of the closing frames are b's alone.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1200;
  s.marks = {{100, "tap a", 1}, {400, "tap b", 2}};
  auto frame = [&](double t, float d, float tiny) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    for (int tag = 10; tag < 14; tag++) {
      pf::Mutation m{16, tag, -1, "View", 2, std::fabs(d)};
      m.dh = d;
      c.mutations.push_back(m);
    }
    c.mutations.push_back({16, 30, -1, "ScrollView", 1});  // its content size: not measured
    pf::Mutation fade{16, 31, -1, "View", 1, std::fabs(tiny)};
    fade.dy = tiny;
    c.mutations.push_back(fade);
    s.commits.push_back(c);
  };
  float open[] = {1, 4, 7, 10, 13, 15, 13, 10, 7, 4, 2};
  double t = 250;
  for (float d : open) { frame(t, d, -0.3f); t += 16; }  // a: 250 to 410, past b's mark
  pf::Commit react;  // b's React commit
  react.t0 = 430; react.t1 = 432; react.mountT = 436; react.source = 1;
  react.mutations = {{16, 9, -1, "View", 1}};
  s.commits.push_back(react);
  float close[] = {-0.6f, -5, -10, -15, -18, -15, -10, -5, -1};
  t = 448;
  for (float d : close) { frame(t, d, 0.1f); t += 16; }
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 11);
    CHECK_EQ(num(iv->a[1].get("commits")), 10);
    CHECK(!iv->a[1].get("sharedCommits") || num(iv->a[1].get("sharedCommits")) == 0);
  }
}

TEST(perf_attribution_a_staggered_start_after_the_next_mark_stays_with_its_action) {
  // swipe a's React commit gives six rows new values; their fills animate, each starting 60 ms after
  // the one before (withDelay(index * 60)). Most start after swipe b's mark, in frames of their own
  // beside b's drag (separate commits). Every fill frame is a's alone; the drag is b's alone.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1400;
  s.marks = {{100, "swipe a", 1}, {400, "swipe b", 2}};
  pf::Commit react;
  react.t0 = 300; react.t1 = 302; react.mountT = 308; react.source = 1;
  for (int tag = 10; tag < 16; tag++) react.mutations.push_back({16, tag, -1, "View", 1});
  react.mutations.push_back({16, 50, -1, "View", 1});  // the card a re-rendered: what b then drags
  s.commits.push_back(react);
  int fills = 0, drags = 0;
  for (double t = 380; t <= 1000; t += 16.7) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    c.mutations.push_back({16, 9, -1, "RNSVGCircle", 1});  // the ring: not measured
    for (int i = 0; i < 6; i++) {
      double from = 380 + i * 60;
      if (t < from) continue;
      pf::Mutation m{16, 10 + i, -1, "View", 2, float(20 * std::exp(-(t - from) / 200) + 0.5)};
      m.dw = m.move;
      c.mutations.push_back(m);
    }
    s.commits.push_back(c);
    fills++;
  }
  for (double t = 430; t <= 700; t += 16.7) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 4; c.source = 0;
    pf::Mutation m{16, 50, -1, "View", 1, 9};
    m.dx = 9;
    c.mutations = {{16, 51, -1, "Paragraph", 1}, m};
    s.commits.push_back(c);
    drags++;
  }
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 1 + fills);
    CHECK_EQ(num(iv->a[1].get("commits")), drags);
    CHECK(!iv->a[1].get("sharedCommits") || num(iv->a[1].get("sharedCommits")) == 0);
  }
}

TEST(perf_attribution_an_animation_starting_just_after_the_next_mark_is_the_earlier_actions) {
  // tap a's React commit (a row opening) lands 100 ms before tap b's mark; its open waits for layout
  // and starts 5 ms after b's mark. Those frames are a's. Then swipe b drags a view a's commit had
  // re-rendered, in its own commits: b's, not a's.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1200;
  s.marks = {{100, "tap a", 1}, {400, "swipe b", 2}};
  pf::Commit react;
  react.t0 = 300; react.t1 = 302; react.mountT = 308; react.source = 1;
  react.mutations = {{16, 20, -1, "View", 1}, {16, 21, -1, "View", 1}, {16, 50, -1, "View", 1}};
  s.commits.push_back(react);
  int opens = 0, drags = 0;
  for (double t = 405; t <= 700; t += 16.7, opens++) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    c.mutations = {{16, 20, -1, "View", 1}};
    for (int tag : {22, 23}) {  // the row and the rows below it grow (their layout: not in a's commit)
      pf::Mutation m{16, tag, -1, "View", 2, 4};
      m.dh = 4;
      c.mutations.push_back(m);
    }
    if (opens == 0) c.mutations.push_back({16, 50, -1, "View", 1});  // its first frame sets the card's values too
    s.commits.push_back(c);
  }
  for (double t = 445; t <= 640; t += 16.7, drags++) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 4; c.source = 0;
    pf::Mutation m{16, 50, -1, "View", 1, 9};
    m.dx = 9;
    c.mutations = {m};
    s.commits.push_back(c);
  }
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 1 + opens);
    CHECK_EQ(num(iv->a[1].get("commits")), drags);
  }
}

TEST(perf_attribution_a_reversal_a_frame_after_the_actions_commit_with_a_turning_chevron) {
  // tap a opens a row (the rows grow, a chevron rotates: a move with no direction). tap b's React
  // commit lands; the old animation draws one more opening frame, then everything turns back. The
  // opening frames are a's, every closing frame b's alone.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "tap a", 1}, {400, "tap b", 2}};
  auto frame = [&](double t, float d) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    for (int tag = 10; tag < 14; tag++) {
      pf::Mutation m{16, tag, -1, "View", 2, std::fabs(d)};
      m.dh = d;
      c.mutations.push_back(m);
    }
    c.mutations.push_back({16, 30, -1, "View", 1, 1.2f});  // the chevron's rotation
    pf::Mutation row{16, 31, -1, "View", 1, std::fabs(d) / 8};  // a row sliding a little
    row.dy = d / 8;
    c.mutations.push_back(row);
    s.commits.push_back(c);
  };
  int opens = 0, closes = 0;
  for (double t = 200; t <= 460; t += 16.7, opens++) frame(t, 4);
  pf::Commit react;  // b's React commit
  react.t0 = 462; react.t1 = 464; react.mountT = 468; react.source = 1;
  react.mutations = {{16, 9, -1, "View", 1}};
  s.commits.push_back(react);
  frame(470, 4);  // the old animation's last frame
  opens++;
  for (double t = 487; t <= 700; t += 16.7, closes++) frame(t, -4);
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), opens);
    CHECK_EQ(num(iv->a[1].get("commits")), 1 + closes);
    CHECK(!iv->a[1].get("sharedCommits") || num(iv->a[1].get("sharedCommits")) == 0);
  }
}

TEST(perf_attribution_a_container_both_animations_move_goes_back_to_the_earlier_one) {
  // swipe a's spring settles: the card (41) and its container (40) move sideways by fractions of a
  // point. tap b opens a row below: its React commit re-renders the card; the row (50) and the
  // container grow (height) for 12 frames, beside the spring. Then only the spring is left: those
  // frames are a's alone, not shared.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 2000;
  s.marks = {{100, "swipe a", 1}, {600, "tap b", 2}};
  auto mv = [](int tag, float dx, float dh) {
    pf::Mutation m{16, tag, -1, "View", 1, std::sqrt(dx * dx + dh * dh)};
    m.dx = dx;
    m.dh = dh;
    return m;
  };
  int k = 0, shared = 0, alone = 0;
  for (double t = 110; t <= 1500; t += 16.7, k++) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    float sw = float(0.8 * std::exp(-(t - 110) / 400) * std::cos((t - 110) / 120));  // the spring swinging
    bool open = t > 640 && t < 640 + 12 * 16.7;
    c.mutations = {{16, 42, -1, "Paragraph", 1}, mv(41, sw, 0), mv(40, sw, open ? 4.0f : 0)};
    if (open) c.mutations.push_back(mv(50, 0, 4));
    s.commits.push_back(c);
    if (t > 600) (open ? shared : alone)++;
  }
  pf::Commit react;
  react.t0 = 615; react.t1 = 617; react.mountT = 622; react.source = 1;
  react.mutations = {{16, 41, -1, "View", 1}, {16, 40, -1, "View", 1}, {16, 50, -1, "View", 1}};
  s.commits.push_back(react);
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[1].get("commits")), 1 + shared);
    CHECK_EQ(num(iv->a[1].get("sharedCommits")), shared);
    CHECK(alone > 30);
  }
}

TEST(perf_attribution_a_reversal_after_a_late_frame_of_the_old_animation) {
  // As on a busy Android device: after tap b's React commit the old opening draws one more frame
  // 61 ms later, then the close starts 15 ms after that (76 ms after the commit). The close is b's
  // alone. (Its React commit lands 225 ms after its mark: a busy JS thread.)
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "tap a", 1}, {300, "tap b", 2}};
  auto frame = [&](double t, float d) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    for (int tag = 10; tag < 14; tag++) {
      pf::Mutation m{16, tag, -1, "View", 2, std::fabs(d)};
      m.dh = d;
      c.mutations.push_back(m);
    }
    s.commits.push_back(c);
  };
  int opens = 0, closes = 0;
  for (double t = 200; t <= 520; t += 16.7, opens++) frame(t, 4);
  pf::Commit react;
  react.t0 = 525; react.t1 = 527; react.mountT = 531; react.source = 1;
  react.mutations = {{16, 9, -1, "View", 1}};
  s.commits.push_back(react);
  frame(586, 4);
  opens++;
  for (double t = 601; t <= 800; t += 16.7, closes++) frame(t, -3);
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), opens);
    CHECK_EQ(num(iv->a[1].get("commits")), 1 + closes);
    CHECK(!iv->a[1].get("sharedCommits") || num(iv->a[1].get("sharedCommits")) == 0);
  }
}

TEST(perf_attribution_a_spring_swinging_by_itself_after_the_next_commit_is_not_sent_back) {
  // swipe a's card swings slowly back and forth (a third of a point a frame, turning every 6 frames).
  // tap b's React commit lands just before one of its turns: that turn is the spring's own, and its
  // frames stay a's.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1500;
  s.marks = {{100, "swipe a", 1}, {600, "tap b", 2}};
  int k = 0;
  for (double t = 110; t <= 1300; t += 16.7, k++) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    pf::Mutation m{16, 41, -1, "View", 1, 0.35f};
    m.dx = (k / 6) % 2 ? -0.35f : 0.35f;
    c.mutations = {m};
    s.commits.push_back(c);
  }
  pf::Commit react;
  double turn = 110 + 16.7 * 36;  // k = 36 turns
  react.t0 = turn - 10; react.t1 = react.t0 + 2; react.mountT = react.t0 + 5; react.source = 1;
  react.mutations = {{16, 9, -1, "View", 1}};
  s.commits.push_back(react);
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) CHECK_EQ(num(iv->a[1].get("commits")), 1);  // only its React commit
}

TEST(perf_attribution_a_value_push_does_not_hand_the_earlier_animations_views_over) {
  // swipe a's fills animate (10-12), a ring part (13) changes unmeasured every fourth frame. swipe b
  // drags 20 in commits of its own. 160 ms in, Reanimated pushes every running animation's values
  // to React (one commit, all unmeasured): shared. The fill frames after it stay a's alone.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1200;
  s.marks = {{100, "swipe a", 1}, {400, "swipe b", 2}};
  int k = 0, drags = 0;
  for (double t = 300; t <= 800; t += 16.7, k++) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    for (int tag = 10; tag < 13; tag++) {
      pf::Mutation m{16, tag, -1, "View", 2, 3};
      m.dw = 3;
      c.mutations.push_back(m);
    }
    if (k % 4 == 0) c.mutations.push_back({16, 13, -1, "View", 1});
    s.commits.push_back(c);
  }
  for (double t = 440; t <= 700; t += 16.7, drags++) {
    pf::Commit c;
    c.t0 = t + 3; c.t1 = t + 4; c.mountT = t + 8; c.source = 0;
    pf::Mutation m{16, 20, -1, "View", 1, 9};
    m.dx = 9;
    c.mutations = {m};
    s.commits.push_back(c);
  }
  pf::Commit push;
  push.t0 = 561; push.t1 = 562; push.mountT = 566; push.source = 1;
  push.mutations = {{16, 10, -1, "View", 1}, {16, 11, -1, "View", 1}, {16, 12, -1, "View", 1}, {16, 13, -1, "View", 1}, {16, 20, -1, "View", 1}};
  s.commits.push_back(push);
  pf::RenderCommit rc;
  rc.t = 561.5;
  rc.origins = {"AnimatedComponent(View)"};
  s.renders.push_back(rc);
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[1].get("commits")), drags + 1);
    CHECK_EQ(num(iv->a[1].get("sharedCommits")), 1);
  }
}

TEST(perf_attribution_a_staggered_start_inside_a_shared_frame_stays_with_its_action) {
  // swipe a's commit set fills 10-13, staggered. b's drag (20) starts; one frame carries the drag and
  // the fills together, and fill 13 starts in that frame. The fill frames after it (their own commits)
  // are a's alone.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1200;
  s.marks = {{100, "swipe a", 1}, {400, "swipe b", 2}};
  pf::Commit react;
  react.t0 = 300; react.t1 = 302; react.mountT = 308; react.source = 1;
  for (int tag = 10; tag < 14; tag++) react.mutations.push_back({16, tag, -1, "View", 1});
  s.commits.push_back(react);
  auto fill = [](int tag, float w) {
    pf::Mutation m{16, tag, -1, "View", 2, w};
    m.dw = w;
    return m;
  };
  int fillsAfter = 0, drags = 0;
  for (double t = 320; t <= 800; t += 16.7) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    for (int tag = 10; tag < 13; tag++) c.mutations.push_back(fill(tag, 5));
    bool both = t > 500 && t < 517;
    if (t > 500) c.mutations.push_back(fill(13, both ? 20 : 5));
    if (both) {
      pf::Mutation d{16, 20, -1, "View", 1, 9};
      d.dx = 9;
      c.mutations.push_back(d);
    }
    s.commits.push_back(c);
    if (t > 400 && !both) fillsAfter++;
  }
  for (double t = 450; t <= 750; t += 16.7, drags++) {
    pf::Commit c;
    c.t0 = t + 4; c.t1 = t + 5; c.mountT = t + 9; c.source = 0;
    pf::Mutation d{16, 20, -1, "View", 1, 9};
    d.dx = 9;
    c.mutations = {d};
    s.commits.push_back(c);
  }
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[1].get("commits")), drags + 1);
    CHECK_EQ(num(iv->a[1].get("sharedCommits")), 1);
    CHECK(fillsAfter > 20);
  }
}

TEST(perf_a_fast_refresh_is_its_own_window_not_the_last_tap) {
  // finance-sample: tap st-sync, then Storm.tsx is edited 1 s later; the refresh remounts the screen
  // (create 21 / delete 21, 1176 ms after the tap). It is not the tap's, and its findings read
  // "after a Fast Refresh".
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 3000;
  s.marks = {{100, "tap st-sync", 1}, {1270, pf::kFastRefreshMark, 2}};
  pf::Commit own;
  own.t0 = 218; own.t1 = 219; own.mountT = 225; own.source = 1;
  own.mutations = {{18, 40, -1, "View", 1}};
  s.commits.push_back(own);
  pf::Commit refresh;
  refresh.t0 = 1276; refresh.t1 = 1277; refresh.mountT = 2900; refresh.source = 1;
  for (int i = 0; i < 21; i++) refresh.mutations.push_back({16, 100 + i, -1, "View", 1});
  s.commits.push_back(refresh);
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("commits")), 1);
    CHECK_EQ(num(iv->a[1].get("commits")), 1);
  }
  bool after = false;
  for (auto &f : a.get("findings")->a) after = after || str(f.get("message")).find("after a Fast Refresh") != std::string::npos;
  CHECK(after);
}

namespace {
// finance-sample's anim stress screen: tap an-loop-toggle spins an-spin (view 42, its frame swinging
// as it turns) forever; 3 s later tap an-burst starts 40 bars (100..139) growing for 500 ms.
uitq::perf::Session loopAndBurst(double stallMs) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 5000;
  s.marks = {{100, "tap an-loop-toggle", 1}, {3500, "tap an-burst", 2}};
  auto frame = [&](double t, std::vector<pf::Mutation> ms) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 4; c.source = 0;
    c.mutations = std::move(ms);
    s.commits.push_back(c);
  };
  auto spin = [&](double t) {
    pf::Mutation m{16, 42, -1, "View", 1, 6};
    m.dw = m.dh = float(5 * std::sin(t / 160));
    if (std::fabs(m.dw) < 0.3f) m.dw = m.dh = 0.3f;
    return m;
  };
  pf::Commit own;
  own.t0 = 210; own.t1 = 211; own.mountT = 214; own.source = 1;
  own.mutations = {{16, 42, -1, "View", 1}};
  s.commits.push_back(own);
  double iv = 1000.0 / 60, t = 230;
  for (; t < 3560; t += iv) frame(t, {spin(t)});
  t += stallMs;  // the burst's touch holds the UI thread up
  pf::Mutation catchUp = spin(t - stallMs - iv);
  catchUp.move = 20; catchUp.dw *= 3; catchUp.dh *= 3;
  frame(t, {catchUp});
  if (stallMs > 0) {  // the next frame follows at once (as on the device)
    t += 9;
    frame(t, {spin(t)});
  }
  pf::Commit burst;
  burst.t0 = t + 10; burst.t1 = t + 11; burst.mountT = t + 14; burst.source = 1;
  burst.mutations = {{16, 7, -1, "Paragraph", 1}, {16, 42, -1, "View", 1}};
  s.commits.push_back(burst);
  for (int f = 0; f < 34; f++) {
    double ft = t + 40 + f * iv;
    std::vector<pf::Mutation> ms = {spin(ft)};
    for (int b = 0; b < 40; b++) {
      pf::Mutation m{16, 100 + b, -1, "View", 1, f == 0 ? -1.0f : 0.33f};
      if (f > 0) m.dw = 0.33f;
      ms.push_back(m);
    }
    frame(ft, ms);
  }
  for (double ft = t + 40 + 34 * iv; ft < 4900; ft += iv) frame(ft, {spin(ft)});
  return s;
}
}  // namespace

TEST(perf_a_burst_beside_an_endless_loop_shares_its_frames) {
  // iOS: the burst's 34 frames carry the loop's view too: both animations' (shared); the loop keeps
  // every frame of its own. The bars' first values come unmeasured beside the spinning view: 40
  // views it never moved are not the loop's.
  // Android: the touch stalls the UI thread 120 ms; the loop's next frame catches up the way it was
  // going: still the loop's, not the burst's start.
  for (double stall : {0.0, 120.0}) {
    Json a = uitq::perf::analyze(loopAndBurst(stall));
    const Json *iv = a.get("interactions");
    CHECK(iv && iv->a.size() == 2);
    if (!iv || iv->a.size() != 2) continue;
    CHECK_EQ(num(iv->a[1].get("commits")), 35);  // its own commit and its 34 frames
    CHECK_EQ(num(iv->a[1].get("sharedCommits")), 34);
    CHECK(num(iv->a[0].get("commits")) > 250);
  }
}

TEST(perf_leaves_react_natives_logbox_surface_out) {
  // finance-sample's st-arm throws into an error boundary; in dev React Native opens LogBox's
  // inspector on a surface of its own (21): its commits and 80 creates are not the tap's.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 2000;
  s.marks = {{100, "tap st-arm", 1}};
  pf::Commit own;
  own.t0 = 150; own.t1 = 151; own.mountT = 160; own.source = 1; own.surface = 11;
  own.mutations = {{16, 40, -1, "Paragraph", 1}};
  s.commits.push_back(own);
  for (int i = 0; i < 8; i++) {
    pf::Commit lb;
    lb.t0 = 300 + i * 40; lb.t1 = lb.t0 + 1; lb.mountT = lb.t0 + 9; lb.source = 1; lb.surface = 21;
    for (int k = 0; k < 10; k++) lb.mutations.push_back({1, 1000 + i * 10 + k, -1, "View", 0});
    s.commits.push_back(lb);
    pf::RenderCommit rc;
    rc.t = lb.t0 + 1; rc.surface = 21; rc.dev = true;
    s.renders.push_back(rc);
  }
  // LogBox's toast mounting in the app's own root (surface 11): a React commit only LogBox rendered in.
  pf::Commit toast;
  toast.t0 = 200; toast.t1 = 201; toast.mountT = 210; toast.source = 1; toast.surface = 11;
  for (int k = 0; k < 11; k++) toast.mutations.push_back({1, 900 + k, -1, "View", 0});
  s.commits.push_back(toast);
  pf::RenderCommit trc;
  trc.t = 202; trc.surface = 11; trc.devOnly = true;
  for (int k = 0; k < 11; k++) trc.devTags.push_back(900 + k);  // the recorder names LogBox's views
  s.renders.push_back(trc);
  // Then the toast's own views move (an animation commit on the app's surface): LogBox's too.
  pf::Commit slide;
  slide.t0 = 290; slide.t1 = 291; slide.mountT = 1260; slide.source = 0; slide.surface = 11;
  slide.mutations = {{16, 900, -1, "SafeAreaView", 2, 3}, {16, 901, -1, "View", 2, 3}};
  s.commits.push_back(slide);
  std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
  std::sort(s.renders.begin(), s.renders.end(), [](const pf::RenderCommit &a, const pf::RenderCommit &b) { return a.t < b.t; });
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 1);
  if (iv && iv->a.size() == 1) {
    CHECK_EQ(num(iv->a[0].get("commits")), 1);
    CHECK(at(&iv->a[0], {"mutations", "create"}) == nullptr);
  }
  // The app restarts: surface 21 and tag 900 are the new process's own views now, and a tap there is the app's.
  s.stop = 4000;
  s.restarts = {{1000, 300, "restart"}};
  s.marks.push_back({1300, "app restarted, recording resumed", 0});
  s.marks.push_back({2000, "tap row", 2});
  pf::Commit mount;
  mount.t0 = 1310; mount.t1 = 1311; mount.mountT = 1320; mount.source = 1; mount.surface = 21;
  mount.mutations = {{1, 900, -1, "View", 0}, {1, 901, -1, "View", 0}};
  s.commits.push_back(mount);
  pf::Commit tapRow;
  tapRow.t0 = 2050; tapRow.t1 = 2051; tapRow.mountT = 2060; tapRow.source = 1; tapRow.surface = 21;
  tapRow.mutations = {{16, 900, -1, "View", 1}};
  s.commits.push_back(tapRow);
  Json b = pf::analyze(s);
  const Json *ib = b.get("interactions");
  CHECK(ib && ib->a.size() == 3);
  if (ib && ib->a.size() == 3) {
    CHECK_EQ(num(ib->a[0].get("commits")), 1);
    CHECK_EQ(num(ib->a[1].get("commits")), 1);
    CHECK_EQ(num(ib->a[2].get("commits")), 1);
  }
}

TEST(perf_reports_a_blocked_js_thread) {
  // finance-sample's an-jank: 20 busy-waits of 100 ms, every 250 ms, after the tap; no commit shows
  // them. The JS-thread probe ran late each time.
  namespace pf = uitq::perf;
  pf::begin("j");
  for (int i = 0; i < 3; i++) pf::jsProbe(pf::nowMs() - 100.0 * (i + 1));  // queued 100-300 ms ago: late
  pf::jsProbe(pf::nowMs() - 5);  // on time: nothing
  {  // late only because of uitq's own walk: not the app's long task
    double now = pf::nowMs();
    pf::toolSpan(now - 190, now - 10);
    pf::jsProbe(now - 200);
  }
  pf::Batch b = pf::takeBatch();
  pf::end();
  CHECK_EQ(b.jsLags.size(), 3u);
  // Over the wire, then the report.
  pf::Chunk c;
  c.session = "p-1"; c.tag = "t"; c.proc = 0; c.seq = 0; c.t0 = 0; c.t1 = 6000; c.wall = 1e12; c.begins = "start"; c.final = true; c.stopT = 6000;
  c.marks = {{100, "tap an-jank", 1}, {5500, "tap an-burst", 2}};
  for (int i = 0; i < 20; i++) c.jsLags.push_back({600 + 250.0 * i, 100});
  pf::Chunk back = pf::chunkFromJson(Json::parse(pf::toJson(c).dump()));
  CHECK_EQ(back.jsLags.size(), 20u);
  pf::Session s = pf::assemble({back});
  Json a = pf::analyze(s);
  const Json *iv = a.get("interactions");
  CHECK(iv && iv->a.size() == 2);
  if (iv && iv->a.size() == 2) {
    CHECK_EQ(num(iv->a[0].get("jsBlockedMs")), 2000);
    CHECK_EQ(num(iv->a[0].get("jsLongTasks")), 20);
    CHECK(iv->a[1].get("jsBlockedMs") == nullptr);
  }
  bool found = false;
  for (auto &f : a.get("findings")->a) found = found || (str(f.get("rule")) == "js-blocked" && str(f.get("message")).find("2000 ms in 20 long tasks") != std::string::npos);
  CHECK(found);
}

TEST(perf_a_context_fan_out_seen_again_is_said_once) {
  // finance-sample's cx screen: each bump renders 12 Readers and the Ticker through one context, and
  // only one changes anything. Five bumps in five taps: one finding, seen in 5 interactions.
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 6000;
  for (int k = 0; k < 5; k++) {
    double t = 100 + k * 1000;
    s.marks.push_back({t, "tap cx-bump", uint64_t(k + 1)});
    pf::Commit c;
    c.t0 = t + 20; c.t1 = t + 21; c.mountT = t + 30; c.source = 1;
    c.mutations = {{16, 500, -1, "Paragraph", 1}};
    s.commits.push_back(c);
    pf::RenderCommit rc;
    rc.t = t + 22;
    for (int i = 0; i < 13; i++) {
      pf::Render r;
      r.type = i < 12 ? "Reader" : "Ticker";
      r.cause = pf::CContext;
      r.hosts = {i < 12 ? 100 + i : 500};
      rc.renders.push_back(r);
    }
    s.renders.push_back(rc);
  }
  Json a = pf::analyze(s);
  int n = 0;
  std::string msg;
  for (auto &f : a.get("findings")->a) if (str(f.get("rule")) == "context-fan-out") n++, msg = str(f.get("message"));
  CHECK_EQ(n, 1);
  CHECK(msg.find("Seen in 5 interactions") != std::string::npos);
}

TEST(perf_findings_after_a_restart_read_after_the_restart) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 2000;
  s.marks = {{100, "swipe", 1}, {500, "app restarted, recording resumed", 0}};
  pf::Commit c;
  c.t0 = 600; c.t1 = 601; c.mountT = 1900; c.source = 1;
  c.mutations = {{16, 50, -1, "View", 1}};
  s.commits.push_back(c);
  Json a = pf::analyze(s);
  bool after = false;
  for (auto &f : a.get("findings")->a) {
    std::string msg = str(f.get("message"));
    CHECK(msg.find("during app restarted") == std::string::npos);
    after = after || msg.find("after the app restarted") != std::string::npos;
  }
  CHECK(after);
}

TEST(perf_attribution_an_earlier_back_and_forth_animation_stays_its_own) {
  // tap a starts a loader that moves 8 pt a frame and turns every 10 frames, at full speed; tap b
  // changes another view. a's turns are its own, not b's.
  namespace pf = uitq::perf;
  for (double bAt : {500.0, 590.0}) {  // b's mark well before a turn, and just before one (598)
    pf::Session s;
    s.start = 0;
    s.stop = 1200;
    s.marks = {{100, "tap a", 1}, {bAt, "tap b", 2}};
    int k = 0;
    for (double t = 102; t <= 1100; t += 16.6, k++) {
      pf::Commit c;
      c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
      float dx = (k / 10) % 2 ? -8.0f : 8.0f;
      pf::Mutation m{16, 5, -1, "View", 1, 8.0f};
      m.dx = dx;
      c.mutations = {m};
      s.commits.push_back(c);
    }
    pf::Commit react;
    react.t0 = bAt + 10; react.t1 = bAt + 12; react.mountT = bAt + 20; react.source = 1;
    react.mutations = {{16, 9, -1, "View", 1}};
    s.commits.push_back(react);
    std::sort(s.commits.begin(), s.commits.end(), [](const pf::Commit &a, const pf::Commit &b) { return a.t0 < b.t0; });
    Json a = pf::analyze(s);
    const Json *iv = a.get("interactions");
    CHECK(iv && iv->a.size() == 2);
    if (iv && iv->a.size() == 2) CHECK_EQ(num(iv->a[1].get("commits")), 1);  // only its React commit
  }
}

TEST(perf_findings_name_deep_views_and_flag_animation_tails) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 2300;
  s.marks = {{100, "swipe", 1}};
  pf::RenderCommit rc;
  rc.t = 105;
  pf::Render row;
  row.type = "BudgetRow"; row.cause = pf::CProps; row.keys = {"p:id"}; row.hosts = {40}; row.own = {50};
  rc.renders.push_back(row);
  s.renders.push_back(rc);
  // A bar inside the row animates its width (layout), then a spring settles far below a pixel.
  pf::Commit bar;
  bar.t0 = 110; bar.t1 = 111; bar.mountT = 118; bar.source = 0; bar.affected = 150;
  bar.mutations = {{16, 50, -1, "View", 3, 4.0f}};
  s.commits.push_back(bar);
  for (double t = 126; t <= 2200; t += 16) {
    pf::Commit c;
    c.t0 = t; c.t1 = t + 1; c.mountT = t + 6; c.source = 0;
    c.mutations = {{16, 60, -1, "View", 1, t < 300 ? 6.0f : float(0.2 * std::exp(-(t - 300) / 300))}};  // a spring's steps fading
    s.commits.push_back(c);
  }
  Json a = pf::analyze(s);
  bool named = false, tail = false;
  for (auto &f : a.get("findings")->a) {
    std::string rule = str(f.get("rule")), msg = str(f.get("message"));
    if (rule == "layout-thrash") named = msg.find("BudgetRow's View ×1") != std::string::npos;
    if (rule == "animation-tail") tail = msg.find("after it stopped visibly moving") != std::string::npos && num(f.get("evidence")->get("frames")) >= 60;
  }
  CHECK(named);
  CHECK(tail);
  // The same spring also driving a radius and a label's style (updates not measured): still a tail,
  // named by the view it moves. A fade alone (nothing measured) never is.
  {
    pf::Session r = s;
    for (auto &c : r.commits) {
      if (c.t0 < 126) continue;
      c.mutations.push_back({16, 61, -1, "Paragraph", 1});
      if (int(c.t0) % 3 == 0) c.mutations[0].move = -1;  // some frames only change its radius
    }
    Json ra = pf::analyze(r);
    bool rideTail = false;
    for (auto &f : ra.get("findings")->a) {
      if (str(f.get("rule")) != "animation-tail") continue;
      rideTail = num(f.get("evidence")->get("frames")) >= 40 && str(f.get("message")).find("Paragraph") == std::string::npos;
    }
    CHECK(rideTail);
    for (auto &c : r.commits) {
      if (c.t0 >= 126) c.mutations[0].move = -1;
    }
    Json fade = pf::analyze(r);
    for (auto &f : fade.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
    // The spring settling while another View fades in (opacity, not measured): not a tail.
    pf::Session fadeIn = s;
    for (auto &c : fadeIn.commits) {
      if (c.t0 >= 126) c.mutations.push_back({16, 62, -1, "View", 1});
    }
    Json fi = pf::analyze(fadeIn);
    for (auto &f : fi.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
    // Views updated every frame without ever moving measurably (a large title's wrappers while a
    // scroll view bounces back and the title scales, neither measured): no tail to end.
    pf::Session still = s;
    for (auto &c : still.commits) {
      if (c.t0 >= 126) c.mutations = {{16, 60, -1, "View", 1, 0}, {16, 63, -1, "View", 1, 0}};
    }
    Json st = pf::analyze(still);
    for (auto &f : st.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
    // A spring view no recorded component owns, updated inside the row's view: named by the row.
    pf::Session inside = s;
    for (auto &c : inside.commits) {
      for (auto &m : c.mutations) {
        if (m.tag == 60) m.parent = 50;
      }
    }
    Json in = pf::analyze(inside);
    bool rowNamed = false;
    for (auto &f : in.get("findings")->a) {
      if (str(f.get("rule")) == "animation-tail") rowNamed = str(f.get("message")).find("View inside BudgetRow") != std::string::npos;
    }
    CHECK(rowNamed);
    // A spring view whose component never rendered while recording: named by the snapshot taken when
    // recording began.
    pf::Session snap = s;
    snap.names[60] = "MonthCard";
    Json sn = pf::analyze(snap);
    bool cardNamed = false;
    for (auto &f : sn.get("findings")->a) {
      if (str(f.get("rule")) == "animation-tail") cardNamed = str(f.get("message")).find("MonthCard's View") != std::string::npos;
    }
    CHECK(cardNamed);
  }
  // Steady slow motion (a marquee, a progress bar: 0.2 pt a frame, 48 pt in all) is seen: no tail.
  {
    pf::Session m;
    m.start = 0;
    m.stop = 2200;
    m.marks = {{100, "load", 1}};
    for (double t = 110; t <= 2110; t += 8.33) {
      pf::Commit c;
      c.t0 = t; c.t1 = t + 1; c.mountT = t + 4; c.source = 0;
      c.mutations = {{16, 70, -1, "View", 1, 0.2f}};
      m.commits.push_back(c);
    }
    Json b = pf::analyze(m);
    for (auto &f : b.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
    // The same with a hitch at its start, and an ease-out over 20 pt in 1 s: seen, no tail either.
    m.commits[5].mutations[0].move = m.commits[6].mutations[0].move = 0.6f;
    for (auto &c : m.commits) c.mutations[0].move = std::min(c.mutations[0].move, 0.07f);
    m.commits[5].mutations[0].move = 0.21f;
    b = pf::analyze(m);
    for (auto &f : b.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
    m.commits.clear();
    for (double t = 110; t <= 1110; t += 8.33) {
      double p0 = 1 - std::pow(1 - (t - 110) / 1000, 3), p1 = 1 - std::pow(1 - std::min(1.0, (t + 8.33 - 110) / 1000), 3);
      pf::Commit c;
      c.t0 = t; c.t1 = t + 1; c.mountT = t + 4; c.source = 0;
      c.mutations = {{16, 70, -1, "View", 1, float(20 * (p1 - p0))}};
      m.commits.push_back(c);
    }
    b = pf::analyze(m);
    for (auto &f : b.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
    // A progress bar filling 17 pt over 10 s (1.7 pt/s: under half a point per quarter second, but
    // seen over time): no tail.
    m.commits.clear();
    m.stop = 10300;
    for (double t = 110; t <= 10110; t += 16.67) {
      pf::Commit c;
      c.t0 = t; c.t1 = t + 1; c.mountT = t + 4; c.source = 0;
      c.mutations = {{16, 70, -1, "View", 1, 0.028f}};
      m.commits.push_back(c);
    }
    b = pf::analyze(m);
    for (auto &f : b.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
    // Two small nudges of 20 frames each, 2 s apart: not one 2-second tail.
    m.commits.clear();
    for (double base : {200.0, 2500.0}) {
      for (int k = 0; k < 20; k++) {
        pf::Commit c;
        c.t0 = base + k * 16.67; c.t1 = c.t0 + 1; c.mountT = c.t0 + 4; c.source = 0;
        c.mutations = {{16, 70, -1, "View", 1, 0.01f}};
        m.commits.push_back(c);
      }
    }
    b = pf::analyze(m);
    for (auto &f : b.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
  }
  // Visible movement, or changes it cannot measure: no tail.
  for (float move : {1.0f, -1.0f}) {
    for (auto &c : s.commits) {
      if (c.mutations[0].tag == 60) c.mutations[0].move = move;
    }
    Json b = pf::analyze(s);
    for (auto &f : b.get("findings")->a) CHECK(str(f.get("rule")) != "animation-tail");
  }
}

TEST(perf_state_too_high_counts_a_components_own_views_not_containers) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "tap"}};
  pf::RenderCommit rc;
  rc.t = 200;
  pf::Render app;
  app.type = "Screen1"; app.cause = pf::CState; app.hosts = {1};
  rc.renders.push_back(app);
  for (int k = 0; k < 12; k++) {
    pf::Render r;
    r.type = "Part" + std::to_string(k); r.cause = pf::CParent; r.parent = 0; r.hosts = {100 + k};
    r.own = {200 + k};  // recorded by an app that notes each component's own views
    rc.renders.push_back(r);
  }
  s.renders.push_back(rc);
  pf::Commit c;
  c.t0 = 201; c.t1 = 202; c.mountT = 205; c.source = 1;
  c.mutations = {{4, 900, 103, "View", 0}};    // a view inserted deep inside, rendered by none of them
  c.touched = {900, 103, 102, 101, 100, 1};     // the containers around it
  s.commits.push_back(c);
  Json a = pf::analyze(s);
  bool fired = false;
  for (auto &f : a.get("findings")->a) fired = fired || (str(f.get("rule")) == "state-too-high" && str(f.get("message")).find("only 0") != std::string::npos);
  CHECK(fired);
}

TEST(js_errors_reported_twice_are_matched_and_unrelated_logs_are_not) {
  CHECK(uitq::sameError("boom", "boom, js engine: hermes"));               // React Native's echo
  CHECK(uitq::sameError("Cannot read property 'x' of undefined", "Uncaught TypeError: Cannot read property 'x' of undefined"));
  CHECK(uitq::sameError("same", "same"));
  CHECK(!uitq::sameError("1", "Warning: list item 1 has no key"));          // short and inside another log
  CHECK(!uitq::sameError("undefined", "Each child should have a key (got undefined)"));
  CHECK(!uitq::sameError("", "x"));
  // React's warnings are format strings: printed as the console does.
  CHECK_EQ(uitq::consoleText({"Each child in a list should have a unique \"key\" prop.%s%s See https://react.dev/link/warning-keys.",
                              "\n\nCheck the render method of `MonthBody`.", ""}),
           std::string("Each child in a list should have a unique \"key\" prop.\n\nCheck the render method of `MonthBody`. See https://react.dev/link/warning-keys."));
  CHECK_EQ(uitq::consoleText({"%cstyled%c %d%% done", "color: red", "", "40", "extra"}), std::string("styled 40% done extra"));
  CHECK_EQ(uitq::consoleText({"no args %s"}), std::string("no args %s"));
  CHECK_EQ(uitq::consoleText({"a", "b"}), std::string("a b"));
  CHECK_EQ(uitq::errorLine("Each child should have a key.\n\nCheck the render method of `MonthBody`.\n    in Tile (at MonthBody.tsx:12)\n    in MonthBody"),
           std::string("Each child should have a key. Check the render method of `MonthBody`."));
  CHECK_EQ(uitq::errorLine("TypeError: x is undefined\n    at foo (bundle.js:1)"), std::string("TypeError: x is undefined"));
  CHECK_EQ(uitq::errorLine("  in the middle\nof it"), std::string("in the middle of it"));
  CHECK_EQ(uitq::errorLine("Expected a value\nat least 2 were given"), std::string("Expected a value at least 2 were given"));
}

TEST(perf_wire_keeps_own_views_and_movement) {
  namespace pf = uitq::perf;
  pf::Chunk c;
  c.session = "p-1"; c.tag = "t";
  pf::RenderCommit rc;
  pf::Render r;
  r.type = "Row"; r.hosts = {1}; r.own = {2, 3};
  rc.renders.push_back(r);
  c.renders.push_back(rc);
  pf::Commit k;
  k.mutations = {{16, 2, -1, "View", 1, 0.123f}, {16, 3, -1, "Paragraph", 1}};
  k.mutations[0].dx = -0.12f;
  k.mutations[0].dy = 3.5f;
  c.commits.push_back(k);
  pf::Chunk back = pf::chunkFromJson(Json::parse(pf::toJson(c).dump()));
  CHECK(back.renders[0].renders[0].own == std::vector<int>({2, 3}));
  CHECK(std::fabs(back.commits[0].mutations[0].move - 0.12f) < 1e-4);
  CHECK(back.commits[0].mutations[1].move < 0);
  CHECK(std::fabs(back.commits[0].mutations[0].dx + 0.12f) < 1e-4 && std::fabs(back.commits[0].mutations[0].dy - 3.5f) < 1e-4);
  // A resize alone: position unchanged, size changed.
  pf::Commit r2;
  r2.mutations = {{16, 4, -1, "View", 1, 2.5f}};
  r2.mutations[0].dh = -2.5f;
  c.commits = {r2};
  pf::Chunk back2 = pf::chunkFromJson(Json::parse(pf::toJson(c).dump()));
  const auto &m2 = back2.commits[0].mutations[0];
  CHECK(m2.dx == 0 && m2.dy == 0 && m2.dw == 0 && std::fabs(m2.dh + 2.5f) < 1e-4);
}

TEST(perf_state_too_high_skips_a_librarys_internal_provider_whatever_its_name) {
  // expo-router's RoutingQueueProvider (written by ExpoRoot) and its navigator's Content (written by
  // ContextNavigator, the same name as an app component) change state on a tab switch and render the
  // navigation tree. Not the app's to move. The app's TabBar (written by the navigator, creating the
  // app's icons) is.
  namespace pf = uitq::perf;
  auto session = [](const std::string &type, const std::string &owner, const std::string &childType) {
    pf::Session s;
    s.start = 0;
    s.stop = 1000;
    s.marks = {{100, "tap tab", 1}};
    pf::RenderCommit rc;
    rc.t = 120;
    pf::Render top;
    top.type = type; top.owner = owner; top.cause = pf::CState; top.hosts = {1};
    rc.renders.push_back(top);
    for (int k = 0; k < 14; k++) {
      pf::Render r;
      r.type = k == 0 ? childType : "Item" + std::to_string(k);
      r.owner = k == 0 ? type : childType;
      r.cause = pf::CParent; r.parent = k == 0 ? 0 : 1; r.hosts = {100 + k};
      rc.renders.push_back(r);
    }
    s.renders.push_back(rc);
    return pf::analyze(s);
  };
  auto fires = [](const Json &a, const std::string &subject) {
    for (auto &f : a.get("findings")->a) {
      if (str(f.get("rule")) == "state-too-high" && str(f.get("evidence")->get("subject")) == subject) return true;
    }
    return false;
  };
  CHECK(!fires(session("RoutingQueueProvider", "ExpoRoot", "BaseNavigationContainer"), "RoutingQueueProvider"));
  CHECK(!fires(session("Content", "ContextNavigator", "NavigationContent"), "Content"));
  CHECK(fires(session("TabBar", "BottomTabView", "CardsIcon"), "TabBar"));
  CHECK(fires(session("Content", "BudgetsScreen", "MonthCard"), "Content"));
  CHECK(fires(session("RootLayout", "ExpoRoot", "Stack"), "RootLayout"));
}

TEST(perf_state_too_high_does_not_count_a_view_only_moved_to_another_parent) {
  // Android reports a scroll view removed and inserted again when a wrapper around it starts being
  // flattened: the scroll view did not change what is shown (iOS reports nothing).
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "tap row", 1}};
  pf::RenderCommit rc;
  rc.t = 125;
  pf::Render top;
  top.type = "Screen1"; top.cause = pf::CState; top.hosts = {1};
  rc.renders.push_back(top);
  for (int k = 0; k < 14; k++) {
    pf::Render r;
    r.type = k == 0 ? "List" : "Item" + std::to_string(k);
    r.cause = pf::CParent; r.parent = 0; r.hosts = {100 + k}; r.own = {200 + k};
    rc.renders.push_back(r);
  }
  s.renders.push_back(rc);
  pf::Commit c;
  c.t0 = 120; c.t1 = 122; c.mountT = 130; c.source = 1;
  c.mutations = {{8, 100, 50, "ScrollView", 0}, {4, 100, 46, "ScrollView", 0}, {16, 113, -1, "View", 1}};
  s.commits.push_back(c);
  bool found = false;
  Json a = pf::analyze(s);
  for (auto &f : a.get("findings")->a) {
    if (str(f.get("rule")) != "state-too-high") continue;
    found = true;
    CHECK_EQ(num(f.get("evidence")->get("changedSomething")), 1);  // Item13 only, not List
  }
  CHECK(found);
}

TEST(perf_findings_skip_library_internals_and_name_memo_candidates_and_leaving_screens) {
  namespace pf = uitq::perf;
  CHECK_EQ(pf::componentName("BudgetsScreen(./budgets.tsx)"), "BudgetsScreen");
  CHECK_EQ(pf::componentName("Animated(View)"), "Animated(View)");
  CHECK(pf::isLibraryComponent("NativeStackNavigatorContent") && pf::isLibraryComponent("Path") && !pf::isLibraryComponent("Chevron"));
  pf::Session s;
  s.start = 0;
  s.stop = 2000;
  s.marks = {{100, "swipe", 1}, {1000, "back", 2}};
  pf::RenderCommit rc;
  rc.t = 150;
  rc.origins = {"BudgetsScreen"};
  pf::Render screen;
  screen.type = "BudgetsScreen"; screen.cause = pf::CState; screen.hosts = {1};
  rc.renders.push_back(screen);
  // Library internals handing each other new objects: not the app's.
  pf::Render internal;
  internal.type = "SceneView"; internal.owner = "Content"; internal.cause = pf::CProps; internal.keys = {"o:options", "f:clearOptions"}; internal.parent = 0;
  rc.renders.push_back(internal);
  // The app's gesture built in render.
  pf::Render gd;
  gd.type = "GestureDetector"; gd.owner = "BudgetsScreen"; gd.cause = pf::CProps; gd.keys = {"o:gesture"}; gd.parent = 0; gd.hosts = {2};
  rc.renders.push_back(gd);
  // Two Chevrons rendered with the same props, each with an Svg and a Path inside, nothing changed
  // (few enough that BudgetsScreen's state change is not state-too-high, which would explain them).
  for (int k = 0; k < 2; k++) {
    pf::Render ch;
    ch.type = "Chevron"; ch.owner = "BudgetsScreen"; ch.cause = pf::CParent; ch.parent = 0; ch.hosts = {10 + k};
    rc.renders.push_back(ch);
    int at = int(rc.renders.size()) - 1;
    pf::Render svg;
    svg.type = "Svg"; svg.owner = "Chevron"; svg.cause = pf::CParent; svg.parent = at; svg.hosts = {10 + k};
    rc.renders.push_back(svg);
    pf::Render path;
    path.type = "Path"; path.owner = "Chevron"; path.cause = pf::CParent; path.parent = int(rc.renders.size()) - 1; path.hosts = {20 + k};
    rc.renders.push_back(path);
  }
  s.renders.push_back(rc);
  // Back: a load finished on the leaving screen (20 views created), then the pop destroyed them
  // with the screen's 30 older views.
  pf::Commit load;
  load.t0 = 1100; load.t1 = 1101; load.mountT = 1110; load.source = 1;
  for (int k = 0; k < 20; k++) load.mutations.push_back({1, 600 + k, -1, "Paragraph", 0});
  pf::Commit pop;
  pop.t0 = 1300; pop.t1 = 1301; pop.mountT = 1310; pop.source = 1;
  for (int k = 0; k < 20; k++) pop.mutations.push_back({2, 600 + k, -1, "Paragraph", 0});
  for (int k = 0; k < 30; k++) pop.mutations.push_back({2, 700 + k, -1, "View", 0});
  s.commits = {load, pop};
  Json a = pf::analyze(s);
  bool gesture = false, memo = false, leaving = false;
  for (auto &f : a.get("findings")->a) {
    std::string rule = str(f.get("rule")), msg = str(f.get("message"));
    CHECK(msg.find("SceneView") == std::string::npos);
    CHECK(!(rule == "memo-candidate" && (msg.rfind("Svg", 0) == 0 || msg.rfind("Path", 0) == 0)));
    if (rule == "unstable-prop") gesture = msg.find("BudgetsScreen gives GestureDetector a new gesture") != std::string::npos &&
                                          msg.find("attached to its view again") != std::string::npos && msg.find("navigator") == std::string::npos;
    if (rule == "memo-candidate") memo = msg.find("React.memo(Chevron)") != std::string::npos && msg.find("4 components inside it") != std::string::npos;
    if (rule == "views-recreated") leaving = msg.find("screen that was already leaving") != std::string::npos;
  }
  CHECK(gesture);
  CHECK(memo);
  CHECK(leaving);
}

TEST(perf_findings_name_the_app_cause_and_the_fix) {
  namespace pf = uitq::perf;
  pf::Session s;
  s.start = 0;
  s.stop = 1000;
  s.marks = {{100, "tap sheet-cancel", 1}};
  pf::RenderCommit rc;
  rc.t = 150;
  rc.origins = {"BudgetsScreen"};
  // BudgetsScreen's state renders 12 icons that change nothing; it creates their d and the screen options anew.
  pf::Render screen;
  screen.type = "BudgetsScreen"; screen.cause = pf::CState; screen.hosts = {1};
  rc.renders.push_back(screen);
  for (int k = 0; k < 12; k++) {
    pf::Render r;
    r.type = "StrokeIcon"; r.owner = "BudgetsScreen"; r.cause = pf::CProps; r.keys = {"o:d"}; r.parent = 0; r.hosts = {50 + k};
    rc.renders.push_back(r);
  }
  pf::Render opts;
  opts.type = "StackScreen"; opts.owner = "BudgetsScreen"; opts.cause = pf::CProps; opts.keys = {"o:options"}; opts.parent = 0;
  rc.renders.push_back(opts);
  for (int k = 0; k < 3; k++) {  // a react-navigation internal rendering 3 times: never a subject
    pf::Render nav;
    nav.type = "PreventRemovalProvider"; nav.cause = pf::CParent; nav.hosts = {90};
    pf::RenderCommit more;
    more.t = 160 + k;
    more.renders = {nav};
    s.renders.push_back(more);
  }
  s.renders.insert(s.renders.begin(), rc);
  // A row width animation: a native commit updating 12 views' props, laying out 150 nodes.
  pf::Commit anim;
  anim.t0 = 300; anim.t1 = 301; anim.mountT = 310; anim.source = 0; anim.affected = 150;
  for (int k = 0; k < 12; k++) anim.mutations.push_back({16, 400 + k, -1, "View", 1});
  // A placeholder replaced by the content: created, then destroyed.
  pf::Commit sk;
  sk.t0 = 200; sk.t1 = 201; sk.mountT = 210; sk.source = 1;
  for (int k = 0; k < 4; k++) sk.mutations.push_back({1, 500 + k, -1, "Paragraph", 0});
  pf::Commit content;
  content.t0 = 400; content.t1 = 401; content.mountT = 410; content.source = 1;
  for (int k = 0; k < 4; k++) content.mutations.push_back({2, 500 + k, -1, "Paragraph", 0});
  s.commits = {sk, anim, content};
  Json a = pf::analyze(s);
  bool state = false, given = false, thrash = false, brief = false;
  for (auto &f : a.get("findings")->a) {
    std::string rule = str(f.get("rule")), msg = str(f.get("message"));
    CHECK(msg.find("PreventRemovalProvider") == std::string::npos);
    if (rule == "state-too-high") state = msg.find("Memoizing alone will not help: BudgetsScreen creates ") != std::string::npos && msg.find("StrokeIcon's d") != std::string::npos;
    if (rule == "unstable-prop") given = msg.find("BudgetsScreen gives StackScreen a new options") != std::string::npos;
    if (rule == "layout-thrash") thrash = msg.find("animate a transform") != std::string::npos && msg.find("View ×12") != std::string::npos;
    if (rule == "views-recreated") brief = msg.find("loading placeholder") != std::string::npos;
  }
  CHECK(state);
  CHECK(given);
  CHECK(thrash);
  CHECK(brief);
}

TEST(perf_nodes_follows_fabrics_rule_and_advises_only_safe_removals) {
  // An Animated.View (collapsable false set by Animated), a collapsable={false} wrapper with a testID,
  // a View with borderWidth 0 (a defined border forms a view), an Android elevation.
  std::string native = screenAt(3, nv(10, 0, 0, 400, 800, "", nv(11, 0, 0, 400, 100, "", nv(12, 0, 0, 400, 100)) + "," +
                                                                   nv(13, 0, 100, 400, 100, "", nv(14, 0, 100, 400, 100)) + "," +
                                                                   nv(15, 0, 200, 400, 100) + "," + nv(16, 0, 300, 400, 100)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"style":{"backgroundColor":"white"}})", arr4(0, 0, 400, 800)),
                         fiber(1, 0, "AnimatedComponent(View)", 0, "null"),
                         fiber(2, 5, "RCTView", 11, R"({"collapsable":false})", arr4(0, 0, 400, 100)),
                         fiber(3, 5, "RCTView", 12, R"({"style":{"backgroundColor":"red"}})", arr4(0, 0, 400, 100)),
                         fiber(1, 5, "RCTView", 13, R"({"collapsable":false,"testID":"w"})", arr4(0, 100, 400, 100)),
                         fiber(5, 5, "RCTView", 14, R"({"style":{"backgroundColor":"red"}})", arr4(0, 100, 400, 100)),
                         fiber(1, 5, "RCTView", 15, R"({"style":{"borderWidth":0}})", arr4(0, 200, 400, 100)),
                         fiber(1, 5, "RCTView", 16, R"({"style":{"elevation":2}})", arr4(0, 300, 400, 100))});
  Json m = query("perfnodes", "{}", native, r);
  const Json *rm = m.get("removable");
  CHECK(rm && rm->a.empty());  // neither the Animated wrapper nor the one with a testID
  CHECK_EQ(num(m.get("viewsForTestIDOnly")), 0);
}

TEST(an_element_inside_a_transparent_parent_is_hidden_not_offscreen) {
  // A screen fading in from opacity 0: its children have no visible rect yet, but they are in view.
  std::string native = screenAt(3, nv(1, 0, 0, 400, 800, "", nv(10, 0, 0, 400, 800, "", nv(11, 300, 140, 40, 40, R"(,"effectiveAlpha":0,"visibleRect":null)"))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"content"})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"month-next"})", arr4(300, 140, 40, 40))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  auto n = find(*m.get("joined"), "month-next");
  CHECK(n && str(n->get("status")) == "hidden");
}

TEST(a_transparent_view_on_android_takes_the_touch_it_is_over) {
  // finance-sample's geo screen: geo-ghost (opacity 0, drawn after) lies over geo-under. Android's
  // snapshot keeps the ghost's visible rect, and Android delivers the touch to it; it paints nothing.
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string native = window(nv(10, 200, 336, 100, 40, R"(,"order":2,"backgroundColor":"#3B5BFDFF")") + "," +
                              nv(11, 190, 326, 120, 60, R"(,"order":3,"alpha":0,"effectiveAlpha":0,"backgroundColor":"#FF0000FF")",
                                 nv(12, 200, 336, 20, 20, R"(,"order":4,"effectiveAlpha":0)")));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"geo-under"})", arr4(200, 336, 100, 40), press),
                         fiber(0, 5, "RCTView", 11, R"({"testID":"geo-ghost"})", arr4(190, 326, 120, 60), press),
                         fiber(2, 5, "RCTView", 12, R"({"testID":"geo-ghost-dot"})", arr4(200, 336, 20, 20))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  CHECK_EQ(str(at(find(*m.get("joined"), "geo-ghost"), {"status"})), "invisible");
  CHECK_EQ(str(at(find(*m.get("joined"), "geo-ghost-dot"), {"status"})), "invisible");
  CHECK_EQ(str(at(find(*m.get("joined"), "geo-under"), {"status"})), "visible");  // nothing is drawn over it
  Json l = query("layers", R"({"at":{"x":250,"y":356},"target":"geo-under"})", native, r);
  CHECK_EQ(str(at(&l, {"touch", "receiver", "testID"})), "geo-ghost");
  CHECK_EQ(str(at(&l, {"touch", "hit", "relation"})), "unrelated");
  bool listed = false;
  for (auto &v : l.get("stack")->a) if (str(v.get("testID")) == "geo-ghost") listed = !truthyJ(v.get("paints")) && truthyJ(v.get("takesTouch"));
  CHECK(listed);
  // iOS gives a transparent view no visible rect: hidden, and the touch reaches geo-under.
  std::string ios = window(nv(10, 200, 336, 100, 40, R"(,"order":2,"backgroundColor":"#3B5BFDFF")") + "," +
                           nv(11, 190, 326, 120, 60, R"(,"order":3,"alpha":0,"effectiveAlpha":0,"visibleRect":null)"));
  CHECK_EQ(str(at(find(*query("measure", R"({"visibleOnly":false})", ios, r).get("joined"), "geo-ghost"), {"status"})), "hidden");
  Json li = query("layers", R"({"at":{"x":250,"y":356}})", ios, r);
  CHECK_EQ(str(at(&li, {"touch", "receiver", "testID"})), "geo-under");
}

TEST(a_pan_hit_slop_that_leaves_out_the_edge_takes_no_drag_there) {
  // The budgets month pan has hitSlop {left: -24}: an edge swipe from x=2 never reaches it.
  std::string gest = R"(,"gestures":[{"kind":"pan","tag":3,"enabled":true,"continuous":true,"hitSlop":{"left":-24},"offsets":{"activeOffsetXStart":-12,"activeOffsetXEnd":12}}])";
  std::string native = screenAt(3, nv(10, 0, 0, 400, 800, "", nv(11, 0, 0, 400, 600, gest, nv(12, 0, 0, 400, 600))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"screen"})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RNGestureHandlerDetector", 11, "{}", arr4(0, 0, 400, 600)),
                         fiber(2, 5, "RCTView", 12, R"({"testID":"budgets-content"})", arr4(0, 0, 400, 600))});
  Json tm = query("touchmap", "{}", native, r);
  const Json *dh = tm.get("dragHosts");
  CHECK(dh && dh->isArr() && dh->a.size() == 1);
  if (!dh || dh->a.empty()) return;
  CHECK_EQ(num(at(&dh->a[0], {"hitRect", "x"})), 24);
  CHECK_EQ(num(at(&dh->a[0], {"hitRect", "w"})), 376);
  auto takers = [&](const char *at) {
    Json l = query("layers", at, native, r);
    const Json *d = ::at(&l, {"touch", "dragTakers"});
    return d && d->isArr() ? d->a.size() : 0;
  };
  CHECK_EQ(takers(R"({"at":{"x":2,"y":300}})"), 0u);
  CHECK_EQ(takers(R"({"at":{"x":100,"y":300}})"), 1u);
}

TEST(the_logbox_toast_is_a_dev_overlay_not_an_app_touchable) {
  std::string native = screenAt(3, nv(1, 0, 0, 400, 800, "", nv(10, 0, 0, 400, 800, "", nv(11, 20, 100, 200, 40)) + "," + nv(20, 10, 700, 380, 48, "", nv(21, 350, 710, 20, 20))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"screen"})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RCTView", 11, R"({"testID":"buy"})", arr4(20, 100, 200, 40), R"(,"handlers":["onPress"])"),
                         fiber(-1, 3, nullptr, 0, "null"),
                         fiber(3, 0, "LogBoxNotificationContainer", 0, "null"),
                         fiber(4, 5, "RCTView", 20, "{}", arr4(10, 700, 380, 48), R"(,"handlers":["onPress"])"),
                         // Its close button: a plain host inside it, no LogBox owner of its own.
                         fiber(5, 5, "RCTView", 21, "{}", arr4(340, 10, 20, 20), R"(,"handlers":["onPress"])")});
  Json tm = query("touchmap", "{}", native, r);
  CHECK(tm.get("nodes") && tm.get("nodes")->a.size() == 1);  // only the app's own touchable
  CHECK_EQ(str(at(&tm, {"devOverlay", "what"})), "React Native LogBox toast (dev only)");
}

TEST(a_react_native_modal_child_takes_the_platform_offset) {
  // RN Modal (iOS page sheet): the RCTModalHostView placeholder stays at 0,0; its child is moved
  // into the presented sheet, 62 pt down.
  std::string native = screenAt(3, nv(1, 0, 0, 400, 800, "", nv(50, 0, 0, 0, 0)) + "," + nv(60, 0, 0, 400, 800, "", nv(51, 0, 62, 400, 700, "", nv(52, 141, 182, 120, 120))));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "ModalHostView", 50, "{}", arr4(0, 0, 400, 700)),  // Fabric's name for RN's Modal
                         fiber(1, 5, "RCTView", 70, "{}", arr4(0, 0, 400, 700)),  // RN's flattened wrapper
                         fiber(2, 5, "RCTView", 51, R"({"testID":"sheet-body"})", arr4(0, 0, 400, 700)),
                         fiber(3, 5, "RCTView", 52, R"({"testID":"sheet-box"})", arr4(141, 120, 120, 120))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  auto box = find(*m.get("joined"), "sheet-box");
  CHECK(box && !truthyJ(box->get("mismatch")));
  CHECK(box && num(at(box, {"react", "layout", "y"})) == 182);
  // The placeholder does not "overflow" because its content moved to the sheet.
  Json sq = query("squeezed", R"({"visibleOnly":false})", native, r);
  bool hostFlagged = false;
  for (auto &n : sq.get("nodes")->a) hostFlagged = hostFlagged || str(n.get("type")) == "ModalHostView";
  CHECK(!hostFlagged);
}

TEST(covered_recognises_a_uniform_overlap_stack) {
  // Four 32 pt avatars, each marginLeft -8: every one but the last is 25% under the next.
  std::string kids, fib;
  std::vector<std::string> fibers = {fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"avatars","style":{"flexDirection":"row"}})", arr4(0, 0, 200, 32))};
  for (int k = 0; k < 4; k++) {
    double x = k * 24.0;
    if (k) kids += ",";
    kids += nv(11 + k, x, 0, 32, 32, R"(,"backgroundColor":"#3B5BFDFF")");
    fibers.push_back(fiber(1, 5, "RCTView", 11 + k, "{\"testID\":\"av-" + std::to_string(k) + "\"}", arr4(x, 0, 32, 32)));
  }
  std::string native = screenAt(3, nv(10, 0, 0, 200, 32, "", kids));
  std::string r = "{\"error\":null,\"nodes\":[";
  for (size_t k = 0; k < fibers.size(); k++) r += (k ? "," : "") + fibers[k];
  r += "]}";
  Json cv = query("covered", "{}", native, r);
  auto a0 = find(*cv.get("nodes"), "av-0");
  CHECK(a0 != nullptr);
  CHECK(a0 && num(at(a0, {"stack", "overlap"})) == 8);
  CHECK(a0 && num(at(a0, {"stack", "count"})) == 3);
  CHECK(a0 && str(at(a0, {"stack", "axis"})) == "x");
}

TEST(align_reports_uneven_gaps) {
  std::string native = screenAt(3, nv(10, 0, 0, 400, 60, "", nv(11, 0, 0, 40, 40) + "," + nv(12, 48, 0, 40, 40) + "," + nv(13, 96, 0, 40, 40) + "," + nv(14, 145, 0, 40, 40)));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 10, R"({"testID":"row","style":{"flexDirection":"row","gap":8}})", arr4(0, 0, 400, 60)),
                         fiber(1, 5, "RCTView", 11, "{}", arr4(0, 0, 40, 40)),
                         fiber(1, 5, "RCTView", 12, "{}", arr4(48, 0, 40, 40)),
                         fiber(1, 5, "RCTView", 13, "{}", arr4(96, 0, 40, 40)),
                         fiber(1, 5, "RCTView", 14, R"({"style":{"marginLeft":1}})", arr4(145, 0, 40, 40))});
  Json a = query("align", R"({"target":"row"})", native, r);
  const Json *sp = a.get("spacing");
  CHECK(sp && str(sp->get("verdict")) == "off");
  CHECK(sp && num(sp->get("spreadPx")) == 3);
  CHECK(sp && num(sp->get("declaredGap")) == 8);
}

TEST(align_judges_a_wrapped_grid_line_by_line) {
  // finance-sample's ly-grid: 300 wide, row, wrap, gap 15, seven 90x40 cells: three lines of
  // 3, 3 and 1, columns at +0, +105, +210, rows at +0, +55, +110. A perfect grid.
  std::string cells;
  std::vector<std::string> fs = {fiber(-1, 3, nullptr, 0, "null"),
                                 fiber(0, 5, "RCTView", 10, R"({"testID":"ly-grid","style":{"width":300,"flexDirection":"row","flexWrap":"wrap","gap":15}})", arr4(0, 0, 300, 150))};
  for (int k = 0; k < 7; k++) {
    double x = (k % 3) * 105, y = (k / 3) * 55;
    cells += (k ? "," : "") + nv(20 + k, x, y, 90, 40);
    fs.push_back(fiber(1, 5, "RCTView", 20 + k, "{}", arr4(x, y, 90, 40)));
  }
  std::string native = screenAt(3, nv(10, 0, 0, 300, 150, "", cells));
  std::string r = "{\"error\":null,\"nodes\":[";
  for (size_t k = 0; k < fs.size(); k++) r += (k ? "," : "") + fs[k];
  r += "]}";
  Json a = query("align", R"({"target":"ly-grid"})", native, r);
  CHECK(at(&a, {"axes", "y", "aligned"}) && at(&a, {"axes", "y", "aligned"})->b);
  const Json *sp = a.get("spacing");
  CHECK(sp && str(sp->get("verdict")) == "ok" && num(sp->get("lines")) == 3);
  CHECK(sp && sp->get("gapsPx")->a.size() == 4);  // 2 + 2 + 0 neighbours on a line
  if (sp) for (auto &g : sp->get("gapsPx")->a) CHECK_EQ(g.n, 45);  // 15 pt at 3x
}

TEST(pressstate_reads_react_state_without_a_native_snapshot) {
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 1, "Pressable", 0, "{}", "null", R"(,"pressState":"RESPONDER_ACTIVE_PRESS_IN")"),
                         fiber(1, 5, "RCTView", 40, R"({"testID":"btn"})", arr4(0, 0, 100, 40)),
                         fiber(0, 5, "RCTView", 41, R"({"testID":"plain"})", arr4(0, 50, 100, 40))});
  Json jr = query("pressstate", "{}", R"({"jsResponderTag":41})", r);
  CHECK_EQ(str(at(&jr, {"responder", "testID"})), "plain");  // a plain View responder, named natively
  Json j = query("pressstate", R"({"match":{"testID":"btn"}})", "null", r);
  CHECK(j.get("nodes") && j.get("nodes")->a.size() == 1);
  if (j.get("nodes") && !j.get("nodes")->a.empty()) CHECK_EQ(str(j.get("nodes")->a[0].get("pressState")), "RESPONDER_ACTIVE_PRESS_IN");
}

TEST(touchmap_presses_where_the_element_takes_the_touch) {
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  // A row (20) whose middle is a "Show more" button (21); a nav bar (22) drawn over the row's top half.
  std::string native = window(
      nv(20, 0, 100, 400, 100, R"(,"order":2,"backgroundColor":"#FFFFFFFF")", nv(21, 100, 140, 200, 30, R"(,"order":3)")) + "," +
      nv(22, 0, 0, 400, 150, R"(,"order":9,"backgroundColor":"#FFFFFFFF")"));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 20, R"({"testID":"row","accessibilityRole":"button"})", arr4(0, 100, 400, 100), press),
                         fiber(1, 5, "RCTView", 21, R"({"testID":"more"})", arr4(100, 140, 200, 30), press),
                         fiber(0, 5, "RCTView", 22, R"({"testID":"nav"})", arr4(0, 0, 400, 150), press)});
  Json m = query("touchmap", "{}", native, r);
  auto row = find(*m.get("nodes"), "row");
  CHECK(row != nullptr);
  if (row) {
    CHECK_EQ(str(at(row, {"touch", "receiver", "testID"})), "row");
    double x = num(at(row, {"at", "x"})), y = num(at(row, {"at", "y"}));
    CHECK(y >= 150 && y < 200);                 // below the nav
    CHECK(!(x >= 100 && x < 300 && y >= 140 && y < 170));  // not on the button
    CHECK(row->get("atReason") != nullptr);
    CHECK(!row->get("coveredBy"));
  }
}

TEST(touchmap_names_from_text_inside_and_implicit_roles) {
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string native = window(nv(30, 0, 0, 200, 50, R"(,"order":2)", nv(31, 10, 10, 100, 20, R"(,"order":3)")) + "," +
                              nv(32, 0, 100, 200, 40, R"(,"order":4)"));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(0, 5, "RCTView", 30, R"({"testID":"send"})", arr4(0, 0, 200, 50), press),
                         fiber(1, 5, "RCTText", 31, R"({})", arr4(10, 10, 100, 20)),
                         fiber(2, 6, nullptr, 0, "null", "null", ",\"text\":\"Send\""),
                         fiber(0, 5, "RCTSinglelineTextInputView", 32, R"({"testID":"amount","accessibilityLabel":"Amount"})", arr4(0, 100, 200, 40), press)});
  Json m = query("touchmap", "{}", native, r);
  auto send = find(*m.get("nodes"), "send");
  auto amount = find(*m.get("nodes"), "amount");
  CHECK(send && str(send->get("contentText")) == "Send");
  CHECK(amount && str(amount->get("role")) == "implicit");
}

TEST(query_malformed_parent_cycles_and_huge_numbers_terminate) {
  // Fiber 1 claims fiber 2 as its parent and 2 claims 1: a walk up from 3 must not loop. Tags and
  // paint orders far outside integer range must not overflow.
  std::string native = "{\"screen\":{\"w\":400,\"h\":800},\"windows\":[" +
                       nv(1, 0, 0, 400, 800, R"(,"order":-1.7e308)", nv(10, 0, 0, 100, 40, R"(,"order":1e300)")) + "," +
                       "{\"tag\":-1.79769e308,\"cls\":\"V\",\"children\":[]}]}";
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                         fiber(2, 1, "A", 0, "{}"),
                         fiber(1, 1, "B", 0, "{}"),
                         fiber(2, 5, "RCTView", 10, R"({"testID":"t","hitSlop":1e308})", arr4(0, 0, 100, 40))});
  for (const char *cmd : {"measure", "touchmap", "covered", "styles"}) query(cmd, "{}", native, r);
  Json l = query("layers", R"({"at":{"x":50,"y":20}})", native, r);
  CHECK(l.get("stack") != nullptr);
}

TEST(layers_fully_hidden_element_is_covered) {
  // A badge (31) entirely under an opaque header (20) drawn after it; a label (32) beside it is free.
  std::string native = window(nv(10, 0, 0, 400, 800, R"(,"order":2)", nv(31, 20, 20, 40, 20, R"(,"order":3,"backgroundColor":"#FF0000FF")") + "," +
                                                                      nv(32, 20, 200, 40, 20, R"(,"order":4,"backgroundColor":"#FF0000FF")")) +
                              "," + nv(20, 0, 0, 400, 100, R"(,"order":5,"backgroundColor":"#FFFFFFFF")"));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"c"})", arr4(0, 0, 400, 800)),
                         fiber(1, 5, "RCTView", 31, R"({"testID":"badge"})", arr4(20, 20, 40, 20)),
                         fiber(1, 5, "RCTView", 32, R"({"testID":"label"})", arr4(20, 200, 40, 20)),
                         fiber(0, 5, "RCTView", 20, R"({"testID":"header"})", arr4(0, 0, 400, 100))});
  Json f = query("fits", "{}", native, r);
  CHECK_EQ(str(at(find(*f.get("nodes"), "badge"), {"status"})), "covered");
  CHECK_EQ(str(at(find(*f.get("nodes"), "label"), {"status"})), "visible");
  CHECK_EQ(str(at(find(*f.get("nodes"), "header"), {"status"})), "visible");
}

TEST(testids_fold_inner_native_views_with_the_same_id) {
  // iOS TextInput: React's wrapper (70) and RN's inner RCTUITextField both carry "field"; a native
  // library view (80) with its own id is still listed.
  std::string native = window(nv(70, 0, 0, 300, 40, ",\"testID\":\"field\"", nv(0, 0, 0, 300, 40, ",\"testID\":\"field\",\"cls\":\"RCTUITextField\"")) + "," +
                              nv(80, 0, 100, 50, 50, ",\"testID\":\"native-badge\""));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTSinglelineTextInputView", 70, R"({"testID":"field"})", arr4(0, 0, 300, 40))});
  Json t = query("testids", R"({"visibleOnly":false})", native, r);
  int field = 0, badge = 0;
  for (auto &e : t.get("testIDs")->a) {
    if (str(e.get("testID")) == "field") field++;
    if (str(e.get("testID")) == "native-badge") badge++;
  }
  CHECK_EQ(field, 1);
  CHECK_EQ(badge, 1);
}

TEST(styles_text_input_placeholder_color) {
  auto run = [](const std::string &nativeText) {
    std::string native = window(nv(70, 0, 0, 300, 48, ",\"style\":{\"text\":" + nativeText + "}"));
    std::string r = react({fiber(-1, 3, nullptr, 0, "null"),
                           fiber(0, 5, "RCTSinglelineTextInputView", 70,
                                 R"({"testID":"field","style":{"color":"#0E1726","fontSize":17},"placeholderTextColor":"#9AA1AE"})",
                                 arr4(0, 0, 300, 48))});
    Json st = query("styles", R"({"visibleOnly":false})", native, r);
    return *find(*st.get("nodes"), "field");
  };
  // Empty: the placeholder is drawn in its declared color; the typing color is not compared.
  Json empty = run(R"({"color":"#9AA1AEFF","textColor":"#0E1726FF","placeholderColor":"#9AA1AEFF","showingPlaceholder":true,"fontSize":17})");
  CHECK_EQ(str(at(&empty, {"react", "text", "placeholderColor"})), "#9AA1AEFF");
  CHECK(at(&empty, {"diffs"})->a.empty());
  // A placeholder drawn in another color is reported as such.
  Json wrongPh = run(R"({"color":"#FF0000FF","showingPlaceholder":true,"fontSize":17})");
  CHECK_EQ(str(at(&wrongPh.get("diffs")->a.at(0), {"prop"})), "text.placeholderColor");
  // With text typed, the text color is compared.
  Json typed = run(R"({"color":"#FF0000FF","showingPlaceholder":false,"fontSize":17})");
  CHECK_EQ(str(at(&typed.get("diffs")->a.at(0), {"prop"})), "text.color");
}

TEST(query_nested_text_is_measured_from_its_paragraph_runs) {
  // "€😀$84,312" + nested ".57": the run boundary is at UTF-16 offset 10 (€ is 1 unit, 😀 is 2).
  std::string runs = R"J(,"textMetrics":{"natural":{"w":200,"h":48},"wrapped":{"w":200,"h":48},"lines":1,"truncated":false,
    "runs":[{"start":0,"end":10,"rects":[{"x":0,"y":10,"w":160,"h":40}]},{"start":10,"end":13,"rects":[{"x":160,"y":16,"w":34.5,"h":28}]}]})J";
  std::string native = window(nv(95, 20, 100, 350, 48, runs));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTText", 95, R"({"testID":"total"})", arr4(20, 100, 350, 48)),
      fiber(1, 6, nullptr, 0, "null", "null", R"(,"text":"€😀$84,312")"),
      fiber(1, 5, "RCTVirtualText", 96, R"({"testID":"cents"})", "null"),
      fiber(3, 6, nullptr, 0, "null", "null", R"(,"text":".57")"),
  });
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  const Json *cents = find(*m.get("joined"), "cents");
  CHECK(cents != nullptr);
  CHECK_EQ(str(at(cents, {"status"})), "flattened");
  CHECK_EQ(num(at(cents, {"textSpan", "start"})), 10);
  CHECK_EQ(num(at(cents, {"textSpan", "end"})), 13);
  CHECK_EQ(num(at(cents, {"textSpan", "screenFrame", "x"})), 180);
  CHECK_EQ(num(at(cents, {"textSpan", "screenFrame", "y"})), 116);
  CHECK_EQ(num(at(cents, {"textSpan", "screenFrame", "w"})), 34.5);
  CHECK_EQ(num(at(cents, {"textSpan", "screenFrame", "h"})), 28);
  // The paragraph itself is not a nested Text and gets no span.
  CHECK(at(find(*m.get("joined"), "total"), {"textSpan"}) == nullptr);
  // Without native runs there is nothing to measure.
  Json m2 = query("measure", R"({"visibleOnly":false})", window(nv(95, 20, 100, 350, 48)), r);
  CHECK(at(find(*m2.get("joined"), "cents"), {"textSpan"}) == nullptr);
}

TEST(a_view_with_no_area_on_screen_is_zero_size_not_offscreen) {
  // finance-sample's geo screen: scale(0) (iOS and Android give it no visible rect), a 0x0 parent, and
  // rotateY 90deg (iOS: a 0-wide frame with a 0-wide visible rect). None is scrolled away; none can be touched.
  std::string native = window(nv(10, 240, 421, 0, 0, R"(,"visibleRect":null)") + "," + nv(11, 200, 261, 0, 0, R"(,"visibleRect":null)") + "," +
                              nv(12, 240, 468.8, 0, 44.4) + "," + nv(13, 200, 261, 60, 30) + "," + nv(14, 20, 20, 300, 0.33));
  std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 10, R"({"testID":"geo-scale0"})", arr4(240, 421, 0, 0)),
                         fiber(0, 5, "RCTView", 11, R"({"testID":"geo-zero"})", arr4(200, 261, 0, 0)),
                         fiber(0, 5, "RCTView", 12, R"({"testID":"geo-edge"})", arr4(240, 471, 0, 40)),
                         fiber(0, 5, "RCTView", 13, R"({"testID":"geo-zero-child"})", arr4(200, 261, 60, 30)),
                         fiber(0, 5, "RCTView", 14, R"({"testID":"hairline"})", arr4(20, 20, 300, 0.33))});
  Json m = query("measure", R"({"visibleOnly":false})", native, r);
  for (const char *id : {"geo-scale0", "geo-zero", "geo-edge"}) CHECK_EQ(str(at(find(*m.get("joined"), id), {"status"})), "zero-size");
  CHECK_EQ(str(at(find(*m.get("joined"), "geo-zero-child"), {"status"})), "visible");
  CHECK_EQ(str(at(find(*m.get("joined"), "hairline"), {"status"})), "visible");  // one pixel high on a 3x screen
}

TEST(a_finger_on_a_nested_text_run_reaches_the_run) {
  // finance-sample's tx-outer: "Read the terms and " + tx-link "the deep part" holding tx-deep "deep".
  // React Native's text hit test makes the innermost run under the finger the touch target.
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string runs = R"J(,"textMetrics":{"natural":{"w":300,"h":20},"wrapped":{"w":300,"h":20},"lines":1,"truncated":false,
    "runs":[{"start":0,"end":19,"rects":[{"x":0,"y":0,"w":150,"h":20}]},{"start":19,"end":23,"rects":[{"x":150,"y":0,"w":30,"h":20}]},
            {"start":23,"end":28,"rects":[{"x":180,"y":0,"w":40,"h":20}]},{"start":28,"end":32,"rects":[{"x":220,"y":0,"w":30,"h":20}]}]})J";
  std::string native = window(nv(95, 20, 100, 350, 20, runs));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTText", 95, R"({"testID":"tx-outer"})", arr4(20, 100, 350, 20), press),
      fiber(1, 6, nullptr, 0, "null", "null", R"(,"text":"Read the terms and ")"),
      fiber(1, 5, "RCTVirtualText", 96, R"({"testID":"tx-link"})", "null", press),
      fiber(3, 6, nullptr, 0, "null", "null", R"(,"text":"the ")"),
      fiber(3, 5, "RCTVirtualText", 97, R"({"testID":"tx-deep"})", "null", press),
      fiber(5, 6, nullptr, 0, "null", "null", R"(,"text":"deep ")"),
      fiber(3, 6, nullptr, 0, "null", "null", R"(,"text":"part")"),
  });
  auto receiver = [&](double x) {
    Json l = query("layers", "{\"at\":{\"x\":" + std::to_string(x) + ",\"y\":110}}", native, r);
    return str(at(&l, {"touch", "receiver", "testID"}));
  };
  CHECK_EQ(receiver(60), "tx-outer");   // "Read the terms"
  CHECK_EQ(receiver(185), "tx-link");   // "the "
  CHECK_EQ(receiver(220), "tx-deep");   // "deep "
  CHECK_EQ(receiver(255), "tx-link");   // "part"
  Json l = query("layers", R"({"at":{"x":220,"y":110},"target":"tx-deep"})", native, r);
  CHECK_EQ(str(at(&l, {"touch", "receiver", "relation"})), "self");
}

TEST(query_scroll_svg_and_nested_text_are_not_false_positives) {
  // Screen 400x800. A vertical scroll view (tag 80) whose content (81) runs past the bottom holds:
  // a row (82) past the bottom, a row (83) wider than the screen, and a horizontal scroll view (84)
  // whose content (85) and last chip (86) run past the right edge.
  // Outside any scroll view: an SVG canvas (90) with a group (91) and a shape (92) larger than the
  // canvas, and a paragraph (95) whose nested Text (96) reports a bogus rect.
  std::string tmWrap = ",\"textMetrics\":{\"natural\":{\"w\":300,\"h\":20},\"wrapped\":{\"w\":150,\"h\":60},\"lines\":3,\"truncated\":false}";
  std::string native = window(
      nv(80, 0, 0, 400, 600, ",\"scroll\":true,\"clips\":true") + "," + nv(81, 0, 0, 400, 1500) + "," +
      nv(82, 0, 700, 400, 200, ",\"visibleRect\":" + rect(0, 700, 400, 0)) + "," + nv(83, 0, 100, 500, 40) + "," +
      nv(84, 0, 200, 400, 50, ",\"scroll\":true,\"clips\":true") + "," + nv(85, 0, 200, 700, 50) + "," + nv(86, 350, 200, 100, 50) + "," +
      nv(90, 10, 650, 24, 24, ",\"clips\":true") + "," + nv(91, 10, 650, 24, 24) + "," + nv(92, 0, 640, 60, 60) + "," +
      nv(95, 20, 700, 150, 60, ",\"clips\":true" + tmWrap));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTScrollView", 80, R"({"testID":"list"})", arr4(0, 0, 400, 600)),
      fiber(1, 5, "RCTScrollContentView", 81, R"({"testID":"content"})", arr4(0, 0, 400, 1500)),
      fiber(2, 5, "RCTView", 82, R"({"testID":"below"})", arr4(0, 700, 400, 200)),
      fiber(2, 5, "RCTView", 83, R"({"testID":"too-wide"})", arr4(0, 100, 500, 40)),
      fiber(2, 5, "RCTScrollView", 84, R"({"testID":"chips","horizontal":true})", arr4(0, 200, 400, 50)),
      fiber(5, 5, "RCTScrollContentView", 85, R"({"testID":"chips-content"})", arr4(0, 200, 700, 50)),
      fiber(6, 5, "RCTView", 86, R"({"testID":"last-chip"})", arr4(350, 200, 100, 50)),
      fiber(0, 5, "RNSVGSvgViewIOS", 90, R"({"testID":"icon"})", arr4(10, 650, 24, 24)),
      fiber(8, 5, "RNSVGGroup", 91, R"({"testID":"icon-group"})", arr4(10, 650, 24, 24)),
      fiber(9, 5, "RNSVGPath", 92, R"({"testID":"icon-path"})", arr4(0, 640, 60, 60)),
      fiber(0, 5, "RCTText", 95, R"({"testID":"para"})", arr4(20, 700, 150, 60)),
      fiber(11, 5, "RCTVirtualText", 0, R"({"testID":"nested"})", arr4(0, 0, 900, 900)),
  });
  Json j = query("fits", R"({"visibleOnly":false})", native, r);
  auto nodes = j.get("nodes");
  auto verdict = [&](const char *id) { return str(at(find(*nodes, id), {"verdict"})); };
  CHECK_EQ(verdict("content"), "overflowing");  // the too-wide row really spills sideways; no exceeds-screen
  CHECK_EQ(verdict("below"), "fits");
  CHECK_EQ(verdict("chips-content"), "fits");
  CHECK_EQ(verdict("last-chip"), "fits");
  CHECK_EQ(verdict("too-wide"), "exceeds-screen");  // a vertical list does not excuse horizontal overflow
  CHECK_EQ(verdict("icon"), "fits");
  CHECK_EQ(verdict("icon-group"), "fits");
  CHECK_EQ(verdict("icon-path"), "fits");
  CHECK_EQ(verdict("para"), "wraps");  // not clipping-content from the nested Text's rect

  Json sq = query("squeezed", R"({"visibleOnly":false})", native, r);
  CHECK(find(*sq.get("nodes"), "too-wide") && !find(*sq.get("nodes"), "para"));

  // measure exposes scroll position; an iOS-style wrapper (no scroll flag) takes it from its scroll child.
  std::string wrapped = window(nv(100, 0, 0, 400, 300, "", nv(0, 0, 0, 400, 300, ",\"scroll\":true,\"contentSize\":{\"w\":400,\"h\":900},\"contentOffset\":{\"x\":0,\"y\":250}")));
  Json m = query("measure", R"({"visibleOnly":false})", wrapped, react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTScrollView", 100, R"({"testID":"w"})", arr4(0, 0, 400, 300))}));
  CHECK_EQ(num(at(find(*m.get("joined"), "w"), {"native", "contentOffset", "y"})), 250);
  CHECK_EQ(num(at(find(*m.get("joined"), "w"), {"native", "contentSize", "h"})), 900);
  CHECK(at(find(*m.get("joined"), "w"), {"native", "scroll"})->b);
  Json sqw = query("squeezed", R"({"visibleOnly":false,"wraps":true})", native, r);
  CHECK(find(*sqw.get("nodes"), "para"));
}

TEST(query_keyboard_covers_text_fields) {
  // Screen 400x800 with a keyboard over the bottom 300. An iOS-style wrapper (110) holds the field
  // view with the input state; 111 is a focused Android-style field half under the keyboard; 112 is
  // a plain view fully under it; 113 is a field above it.
  std::string in = R"(,"input":{"text":"hi","length":2,"focused":true,"secure":false})";
  std::string native = std::string("{\"screen\":{\"w\":400,\"h\":800},\"keyboard\":{\"x\":0,\"y\":500,\"w\":400,\"h\":300},\"windows\":[") +
                       nv(1, 0, 0, 400, 800, "",
                          nv(110, 20, 600, 200, 40, "", nv(0, 20, 600, 200, 40, in)) + "," +
                          nv(111, 20, 480, 200, 40, R"(,"input":{"length":3,"focused":false,"secure":true})") + "," +
                          nv(112, 20, 700, 200, 40) + "," +
                          nv(113, 20, 100, 200, 40, R"(,"input":{"text":"","length":0,"focused":false})")) + "]}";
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTSinglelineTextInputView", 110, R"({"testID":"covered"})", arr4(20, 600, 200, 40)),
      fiber(0, 5, "AndroidTextInput", 111, R"({"testID":"half"})", arr4(20, 480, 200, 40)),
      fiber(0, 5, "RCTView", 112, R"({"testID":"plain"})", arr4(20, 700, 200, 40)),
      fiber(0, 5, "AndroidTextInput", 113, R"({"testID":"above"})", arr4(20, 100, 200, 40)),
  });
  Json j = query("fits", "{}", native, r);
  auto nodes = j.get("nodes");
  auto node = [&](const char *id) { return find(*nodes, id); };
  CHECK_EQ(num(at(&j, {"keyboard", "y"})), 500);
  CHECK_EQ(str(at(node("covered"), {"status"})), "keyboard");
  CHECK_EQ(str(at(node("covered"), {"verdict"})), "under-keyboard");
  CHECK_EQ(num(at(&node("covered")->get("issues")->a[0], {"covered"})), 1);
  CHECK(at(&node("covered")->get("issues")->a[0], {"focused"})->b);
  CHECK_EQ(str(at(node("covered"), {"input", "text"})), "hi");  // lifted from the wrapped field
  CHECK_EQ(str(at(node("half"), {"status"})), "visible");
  CHECK_EQ(num(at(&node("half")->get("issues")->a[0], {"covered"})), 0.5);
  CHECK(at(node("half"), {"input", "text"}) == nullptr);  // secure: length only
  CHECK_EQ(str(at(node("plain"), {"status"})), "keyboard");
  CHECK_EQ(str(at(node("plain"), {"verdict"})), "fits");  // only text fields get under-keyboard
  CHECK_EQ(str(at(node("above"), {"verdict"})), "fits");

  Json sq = query("squeezed", "{}", native, r);
  CHECK(find(*sq.get("nodes"), "covered") && find(*sq.get("nodes"), "half") && !find(*sq.get("nodes"), "plain"));
  // A plain container above a field never inherits its input state.
  std::string nested = std::string("{\"screen\":{\"w\":400,\"h\":800},\"keyboard\":{\"x\":0,\"y\":500,\"w\":400,\"h\":300},\"windows\":[") +
                       nv(1, 0, 0, 400, 800, "", nv(120, 0, 0, 400, 800, "", nv(0, 20, 600, 200, 40, in))) + "]}";
  Json c = query("fits", "{}", nested, react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RNCSafeAreaView", 120, R"({"testID":"wrap"})", arr4(0, 0, 400, 800))}));
  CHECK_EQ(str(at(find(*c.get("nodes"), "wrap"), {"verdict"})), "fits");
  CHECK(at(find(*c.get("nodes"), "wrap"), {"input"}) == nullptr);
  Json ids = query("testids", "{}", native, r);
  CHECK_EQ(str(at(find(*ids.get("testIDs"), "plain"), {"status"})), "keyboard");

  // No keyboard: null in the output, nothing covered.
  std::string noKb = native;
  noKb.replace(noKb.find("{\"x\":0,\"y\":500,\"w\":400,\"h\":300}"), std::string("{\"x\":0,\"y\":500,\"w\":400,\"h\":300}").size(), "null");
  Json k = query("fits", "{}", noKb, r);
  CHECK(k.get("keyboard") && k.get("keyboard")->t == Json::T::Null);
  CHECK_EQ(str(at(find(*k.get("nodes"), "covered"), {"verdict"})), "fits");
}

TEST(styles_normalize_every_color_form) {
  auto c = [](const char *json) {
    Json j = Json::parse(json);
    auto v = uitq::normalizeColor(&j);
    return v ? *v : std::string("none");
  };
  CHECK_EQ(c("\"#3B5BFD\""), "#3B5BFDFF");
  CHECK_EQ(c("\"#fff\""), "#FFFFFFFF");
  CHECK_EQ(c("\"#0008\""), "#00000088");
  CHECK_EQ(c("\"#11223344\""), "#11223344");
  CHECK_EQ(c("\"rgb(255, 0, 0)\""), "#FF0000FF");
  CHECK_EQ(c("\"rgba(0,0,0,0.5)\""), "#00000080");
  CHECK_EQ(c("\"rgb(0 128 255 / 50%)\""), "#0080FF80");
  CHECK_EQ(c("\"hsl(120, 100%, 50%)\""), "#00FF00FF");
  CHECK_EQ(c("\"RebeccaPurple\""), "#663399FF");
  CHECK_EQ(c("\"transparent\""), "#00000000");
  CHECK_EQ(c("4283058941"), "#4A4AFDFF");  // processed 0xFF4A4AFD
  for (const char *bad : {"\"#12\"", "\"#ggg\"", "\"rgb(1,2)\"", "\"notacolor\"", "{}", "null", "1e300", "\"hsl(x,1%,1%)\""}) CHECK_EQ(c(bad), "none");
}

TEST(styles_animated_components_skip_stale_declared_diffs) {
  // Reanimated moved the sheet to opacity 1; React's props still hold the initial 0.
  std::string native = window(nv(140, 0, 0, 200, 40, R"(,"style":{"opacity":1,"backgroundColor":"#FFFFFFFF"})") + "," +
                              nv(141, 0, 50, 200, 40, R"(,"style":{"opacity":1,"backgroundColor":"#FFFFFFFF"})") + "," +
                              nv(142, 0, 100, 200, 40, R"(,"style":{"opacity":1,"backgroundColor":"#FFFFFFFF"})"));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 1, "AnimatedComponent(View)", 0, "{}"),
      fiber(1, 1, "View", 0, "{}"),
      fiber(2, 5, "RCTView", 140, R"({"testID":"sheet","style":{"opacity":0,"backgroundColor":"#fff"}})", arr4(0, 0, 200, 40)),
      fiber(0, 1, "AnimatedNumber", 0, "{}"),
      fiber(4, 5, "RCTView", 141, R"({"testID":"plain","style":{"opacity":0,"backgroundColor":"#fff"}})", arr4(0, 50, 200, 40)),
      // createAnimatedComponent(Pressable): the animated wrapper is three components above the host.
      fiber(0, 1, "AnimatedComponent(Pressable)", 0, "{}"),
      fiber(6, 1, "Pressable", 0, "{}"),
      fiber(7, 1, "Memo", 0, "{}"),
      fiber(8, 1, "View", 0, "{}"),
      fiber(9, 5, "RCTView", 142, R"({"testID":"row","style":{"opacity":0,"backgroundColor":"#fff"}})", arr4(0, 100, 200, 40)),
  });
  Json j = query("styles", R"({"visibleOnly":false})", native, r);
  auto sheet = find(*j.get("nodes"), "sheet");
  auto plain = find(*j.get("nodes"), "plain");
  CHECK(sheet && sheet->get("animated") && sheet->get("animated")->b);
  CHECK(sheet && sheet->get("diffs")->a.empty());
  CHECK(plain && !plain->get("animated"));
  CHECK(plain && !plain->get("diffs")->a.empty());
  auto row = find(*j.get("nodes"), "row");
  CHECK(row && row->get("animated") && row->get("animated")->b);
}

TEST(styles_declared_vs_rendered) {
  // A card: per-side border override, radius clamped to half the 40 pt height, shadow with defaults,
  // blend mode, a Text inheriting color from its parent Text, an SVG path, and a blur view.
  std::string native = window(
      nv(130, 0, 0, 200, 40, R"(,"style":{"backgroundColor":"#3B5BFDFF","borderWidths":{"top":1,"right":1,"bottom":2,"left":1},"borderColors":{"top":"#000000FF","right":"#000000FF","bottom":"#000000FF","left":"#000000FF"},"radii":{"topLeft":20,"topRight":20,"bottomRight":20,"bottomLeft":20},"shadow":{"color":"#000000FF","opacity":0.3,"radius":3,"offsetX":0,"offsetY":-3},"blendMode":"multiply"})") + "," +
      nv(131, 0, 50, 200, 20, R"(,"style":{"text":{"color":"#FF0000FF","fontSize":15,"fontWeight":400,"letterSpacing":0}})") + "," +
      nv(132, 0, 80, 50, 50, R"(,"style":{"svg":{"element":"RNSVGPath","fill":"#12A150FF","stroke":null,"strokeWidth":2,"opacity":1}})") + "," +
      nv(133, 0, 140, 100, 100, R"(,"style":{"backgroundColor":"#FFFFFFFF","borderLayer":true})"));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTView", 130, R"J({"testID":"card","style":[{"backgroundColor":"rgb(59,91,253)","borderWidth":1,"borderBottomWidth":2,"borderRadius":40,"shadowOpacity":0.3,"mixBlendMode":"multiply"}]})J", arr4(0, 0, 200, 40)),
      fiber(0, 5, "RCTText", 0, R"({"testID":"outer","style":{"color":"red","fontSize":15}})", arr4(0, 50, 200, 20)),
      fiber(2, 5, "RCTText", 131, R"({"testID":"inner","style":{"fontWeight":"600"}})", arr4(0, 50, 200, 20)),
      fiber(0, 5, "RNSVGPath", 132, R"({"testID":"slice","fill":{"type":0,"payload":4279411024},"strokeWidth":"2","opacity":1,"d":"M0 0L10 10"})", arr4(0, 80, 50, 50)),
      fiber(0, 5, "RCTView", 133, R"({"testID":"fancy","style":{"backgroundColor":"#fff","borderTopWidth":3,"borderTopLeftRadius":8}})", arr4(0, 140, 100, 100)),
      fiber(0, 5, "ExpoBlurView", 0, R"({"testID":"blur","intensity":60,"tint":"dark"})", arr4(0, 250, 100, 100)),
  });
  Json j = query("styles", R"({"visibleOnly":false})", native, r);
  auto nodes = j.get("nodes");
  auto node = [&](const char *id) { return find(*nodes, id); };
  auto diffProps = [&](const char *id) {
    std::string out;
    if (auto n = node(id)) {
      for (auto &d : n->get("diffs")->a) out += str(d.get("prop")) + ";";
    }
    return out;
  };
  CHECK_EQ(str(at(node("card"), {"react", "backgroundColor"})), "#3B5BFDFF");
  CHECK_EQ(num(at(node("card"), {"react", "borderWidths", "bottom"})), 2);
  CHECK_EQ(num(at(node("card"), {"react", "borderWidths", "left"})), 1);
  CHECK_EQ(str(at(node("card"), {"react", "borderColors", "top"})), "#000000FF");  // RN default
  CHECK_EQ(num(at(node("card"), {"react", "radii", "topLeft"})), 20);           // clamped to h/2
  CHECK_EQ(num(at(node("card"), {"react", "shadow", "offsetY"})), -3);          // RN default
  CHECK_EQ(diffProps("card"), "");
  // inner Text inherits red and 15 from the outer Text and declares 600; native draws 400.
  CHECK_EQ(str(at(node("inner"), {"react", "text", "color"})), "#FF0000FF");
  CHECK_EQ(num(at(node("inner"), {"react", "text", "fontSize"})), 15);
  CHECK_EQ(diffProps("inner"), "text.fontWeight;");
  CHECK_EQ(str(at(node("slice"), {"react", "svg", "fill"})), "#12A150FF");
  CHECK_EQ(num(at(node("slice"), {"react", "svg", "strokeWidth"})), 2);
  CHECK_EQ(str(at(node("slice"), {"react", "svg", "d"})), "M0 0L10 10");
  CHECK_EQ(diffProps("slice"), "");
  CHECK_EQ(diffProps("fancy"), "");  // drawn in a border layer: borders and radii are not compared
  CHECK_EQ(num(at(node("blur"), {"react", "effect", "intensity"})), 60);
  CHECK_EQ(str(at(node("blur"), {"react", "effect", "tint"})), "dark");

  // Mismatches are reported per property.
  std::string off = window(nv(140, 0, 0, 100, 40, R"(,"style":{"backgroundColor":"#FF0000FF","radii":{"topLeft":4,"topRight":4,"bottomRight":4,"bottomLeft":4},"opacity":0.5})") + "," +
                           nv(141, 0, 50, 50, 50, R"(,"style":{"svg":{"fill":"#000000FF","strokeWidth":1}})"));
  Json m = query("styles", R"({"visibleOnly":false,"diffsOnly":true})", off, react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTView", 140, R"({"testID":"box","style":{"backgroundColor":"#00f","borderRadius":8,"mixBlendMode":"screen"}})", arr4(0, 0, 100, 40)),
      fiber(0, 5, "RNSVGRect", 141, R"({"testID":"bar","fill":"#12A150","strokeWidth":3})", arr4(0, 50, 50, 50)),
  }));
  auto mn = m.get("nodes");
  std::string boxDiffs, barDiffs;
  for (auto &d : find(*mn, "box")->get("diffs")->a) boxDiffs += str(d.get("prop")) + ";";
  for (auto &d : find(*mn, "bar")->get("diffs")->a) barDiffs += str(d.get("prop")) + ";";
  CHECK_EQ(boxDiffs, "backgroundColor;opacity;radii.topLeft;radii.topRight;radii.bottomRight;radii.bottomLeft;blendMode;");
  CHECK_EQ(barDiffs, "svg.fill;svg.strokeWidth;");
  CHECK_EQ(m.get("nodes")->a.size(), size_t(2));

  // Containers list their first Text descendant's styles; ids are listed even without styles.
  std::string tabs = window(nv(150, 0, 0, 100, 48) + "," + nv(151, 0, 30, 100, 14, R"(,"style":{"text":{"color":"#3B5BFDFF","fontSize":11}})"));
  Json t = query("styles", R"({"visibleOnly":false})", tabs, react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTView", 150, R"({"testID":"tab-cards"})", arr4(0, 0, 100, 48)),
      fiber(1, 5, "RCTText", 151, R"({"style":{"color":"#3B5BFD","fontSize":11}})", arr4(0, 30, 100, 14)),
  }));
  CHECK_EQ(str(at(find(*t.get("nodes"), "tab-cards"), {"descendantText", "native", "color"})), "#3B5BFDFF");
  CHECK_EQ(num(at(find(*t.get("nodes"), "tab-cards"), {"descendantText", "react", "fontSize"})), 11);

  // measure carries the same block per node.
  Json me = query("measure", R"({"visibleOnly":false})", off, react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 140, R"({"testID":"box","style":{"backgroundColor":"#FF0000"}})", arr4(0, 0, 100, 40))}));
  CHECK(at(find(*me.get("joined"), "box"), {"styles", "diffs"}) != nullptr);
}

TEST(query_match_filters) {
  std::string native = window(nv(70, 0, 0, 10, 10) + "," + nv(71, 0, 20, 10, 10));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 0, "Header", 0, "{}"),
      fiber(1, 5, "RCTText", 70, R"({"testID":"t1"})", arr4(0, 0, 10, 10)),
      fiber(2, 6, nullptr, 0, "null", "null", ",\"text\":\"Buy now\""),
      fiber(0, 5, "RCTView", 71, R"({"testID":"v1"})", arr4(0, 20, 10, 10)),
  });
  auto count = [&](const std::string &params) {
    Json j = query("measure", params, native, r);
    return j.get("joined") ? j.get("joined")->a.size() : 999;
  };
  CHECK_EQ(count("{}"), 2u);
  CHECK_EQ(count(R"({"match":{"testID":"v1"}})"), 1u);
  CHECK_EQ(count(R"({"match":{"tag":70}})"), 1u);
  CHECK_EQ(count(R"({"match":{"type":"RCTText"}})"), 1u);
  CHECK_EQ(count(R"({"match":{"owner":"Header"}})"), 1u);
  CHECK_EQ(count(R"({"match":{"text":"now"}})"), 1u);
  CHECK_EQ(count(R"({"match":{"text":"later"}})"), 0u);
  CHECK_EQ(count(R"({"match":{"testID":5}})"), 2u);
  CHECK_EQ(count(R"({"match":"nope"})"), 2u);
}

TEST(query_tree_nests_prunes_and_caps_depth) {
  std::string native = window(nv(80, 0, 0, 100, 100, "", nv(81, 0, 0, 50, 50) + "," + nv(82, 0, 0, 50, 50, ",\"hidden\":true")));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTView", 80, R"({"testID":"root"})", arr4(0, 0, 100, 100)),
      fiber(1, 5, "RCTView", 81, R"({"testID":"shown"})", arr4(0, 0, 50, 50)),
      fiber(1, 5, "RCTView", 82, R"({"testID":"hidden"})", arr4(0, 0, 50, 50)),
  });
  Json j = query("tree", "{}", native, r);
  auto top = j.get("react");
  CHECK(top && top->a.size() == 1);
  auto kids = at(&top->a[0], {"children"});
  CHECK(kids && kids->a.size() == 1 && str(kids->a[0].get("testID")) == "shown");
  CHECK(j.get("native") && j.get("native")->isObj());

  std::string chain = "{\"nodes\":[{\"parent\":-1,\"kind\":3}";
  for (int i = 1; i <= 2000; i++) chain += ",{\"parent\":" + std::to_string(i - 1) + ",\"kind\":5,\"type\":\"RCTView\",\"rect\":[0,0,1,1]}";
  chain += "]}";
  std::string out = run("tree", R"({"visibleOnly":false})", "null", chain);
  Json deep = Json::parse(out);
  CHECK(deep.isObj());
  int depth = 0;
  const Json *n = deep.get("react");
  bool omitted = false;
  while (n && n->isArr() && !n->a.empty()) {
    depth++;
    if (n->a[0].get("childrenOmitted")) omitted = true;
    n = n->a[0].get("children");
  }
  CHECK(depth <= 401 && depth > 100);
  CHECK(omitted);
}

TEST(query_ignores_bad_parent_links_and_scales) {
  std::string r = "{\"nodes\":[{\"parent\":5,\"kind\":5,\"tag\":1},{\"parent\":1,\"kind\":5,\"tag\":2},{\"parent\":-7,\"kind\":5},"
                  "{\"parent\":1.5,\"kind\":\"x\"},{\"parent\":\"0\",\"kind\":6,\"text\":5},7,null,[]]}";
  Json j = query("tree", R"({"visibleOnly":false})", "null", r);
  CHECK(j.get("joined") && j.get("joined")->isArr());

  std::string big = "{\"nodes\":[{\"parent\":-1,\"kind\":3}";
  for (int i = 1; i <= 20000; i++) big += ",{\"parent\":" + std::to_string((i - 1) / 4) + ",\"kind\":5,\"type\":\"RCTView\",\"tag\":" + std::to_string(i) + ",\"rect\":[0,0,1,1]}";
  big += "]}";
  auto t0 = std::chrono::steady_clock::now();
  Json k = query("measure", R"({"visibleOnly":false})", "null", big);
  double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  CHECK(k.get("joined") && k.get("joined")->a.size() == 20000);
  CHECK(secs < 10);
}

TEST(query_passes_errors_through) {
  Json j = Json::parse(run("measure", "{}", "null", R"({"error":"no-devtools-hook","nodes":[]})", "JS thread did not respond"));
  CHECK_EQ(str(j.get("reactError")), "no-devtools-hook");
  CHECK_EQ(str(j.get("error")), "JS thread did not respond");
}

TEST(testids_lists_react_native_fallback_and_native_only_ids) {
  std::string native = window(
      nv(90, 0, 100, 50, 20, ",\"testID\":\"save\"") + "," +
      nv(91, 0, 10, 50, 20, ",\"testID\":\"from-native\"") + "," +
      nv(0, 200, 50, 30, 30, ",\"testID\":\"system-badge\",\"cls\":\"UIImageView\",\"label\":\"Badge\"") + "," +
      nv(92, 0, 300, 50, 20) + "," + nv(93, 0, 400, 50, 20) + "," +
      nv(94, -900, 0, 50, 20, ",\"visibleRect\":null"));
  std::string r = react({
      fiber(-1, 3, nullptr, 0, "null"),
      fiber(0, 5, "RCTView", 90, R"({"testID":"save"})", arr4(0, 100, 50, 20)),
      fiber(0, 5, "RCTView", 91, "{}", arr4(0, 10, 50, 20)),
      fiber(0, 5, "RCTView", 92, R"({"testID":"row-1"})", arr4(0, 300, 50, 20)),
      fiber(0, 5, "RCTView", 93, R"({"testID":"row-1"})", arr4(0, 400, 50, 20)),
      fiber(0, 5, "RCTView", 94, R"({"testID":"hidden-away"})", arr4(-900, 0, 50, 20)),
      fiber(0, 5, "RCTView", 95, R"({"testID":"Row-2"})", arr4(0, 500, 50, 20)),
  });
  Json j = query("testids", "{}", native, r);
  auto ids = j.get("testIDs");
  CHECK(ids && ids->isArr());
  std::vector<std::string> order;
  for (auto &e : ids->a) order.push_back(str(e.get("testID")));
  CHECK((order == std::vector<std::string>{"from-native", "system-badge", "save", "row-1", "row-1"}));
  CHECK_EQ(str(at(&ids->a[0], {"source"})), "native");
  CHECK_EQ(str(at(&ids->a[1], {"source"})), "native-only");
  CHECK_EQ(str(at(&ids->a[1], {"type"})), "UIImageView");
  CHECK_EQ(str(at(&ids->a[1], {"text"})), "Badge");
  CHECK_EQ(str(at(&ids->a[2], {"source"})), "react");
  CHECK_EQ(num(at(&ids->a[3], {"count"})), 2);
  CHECK_EQ(num(at(&ids->a[2], {"screenFrame", "y"})), 100);
  CHECK(!j.get("joined"));
  auto dup = j.get("duplicateTestIDs");
  CHECK(dup && dup->a.size() == 1 && dup->a[0].s == "row-1");

  Json all = query("testids", R"({"visibleOnly":false})", native, r);
  CHECK_EQ(all.get("testIDs")->a.size(), 7u);
  Json glob = query("testids", R"({"visibleOnly":false,"match":{"testID":"row-*"}})", native, r);
  CHECK_EQ(glob.get("testIDs")->a.size(), 2u);
  Json exact = query("testids", R"({"visibleOnly":false,"match":{"testID":"ROW-1"}})", native, r);
  CHECK_EQ(exact.get("testIDs")->a.size(), 0u);

  Json measured = query("measure", R"({"match":{"testID":"from-native"}})", native, r);
  CHECK_EQ(str(at(&measured.get("joined")->a[0], {"testID"})), "from-native");
  CHECK(measured.get("duplicateTestIDs"));
}

TEST(glob_question_mark_matches_one_character) {
  CHECK(uitq::globMatch("Blue?Bottle*", "Blue Bottle Coffee"));
  CHECK(!uitq::globMatch("a?c", "ac"));
  CHECK(uitq::globMatch("a?c", "abc"));
  CHECK(uitq::globMatch("\xC3\xBC?", "\xC3\xBC\xC3\xA9"));  // one code point, not one byte
  CHECK(!uitq::globMatch("??", "\xC3\xA9"));
  CHECK(uitq::globMatch("*?", "x"));
  CHECK(!uitq::globMatch("*?", ""));
}

TEST(glob_matching_rules) {
  Json native = Json::parse(window(nv(1, 0, 0, 1, 1)));
  auto count = [&](const char *pattern, const char *id) {
    std::string r = react({fiber(-1, 3, nullptr, 0, "null"), fiber(0, 5, "RCTView", 1, std::string("{\"testID\":\"") + id + "\"}", arr4(0, 0, 1, 1))});
    Json j = query("testids", std::string("{\"match\":{\"testID\":\"") + pattern + "\"}}", native.dump(), r);
    return j.get("testIDs")->a.size();
  };
  CHECK_EQ(count("a", "a"), 1u);
  CHECK_EQ(count("a", "ab"), 0u);
  CHECK_EQ(count("*", "anything"), 1u);
  CHECK_EQ(count("a*c", "abbbc"), 1u);
  CHECK_EQ(count("a*c", "abbbd"), 0u);
  CHECK_EQ(count("*-row", "list-row"), 1u);
  CHECK_EQ(count("**x**", "yxy"), 1u);
  CHECK_EQ(count("A*", "abc"), 0u);
}

// ---------------------------------------------------------------------------------------------
// FPS

Json fps(const std::string &params, double now) {
  char *out = UiTreeQueryFpsCommand(params.c_str(), now);
  Json j = Json::parse(out ? out : "");
  UiTreeQueryFree(out);
  CHECK(j.isObj());
  return j;
}

// Delivers `count` vsyncs at `hz` starting at vsync time `t0` (s) and wall clock `ms0`; every
// `skipEvery`-th vsync is missed. Returns the next vsync time.
double frames(double hz, int count, double t0, double ms0, int skipEvery = 0) {
  double t = t0;
  for (int i = 0; i < count; i++) {
    if (skipEvery && i % skipEvery == skipEvery - 1) {
      t += 1.0 / hz;
      continue;
    }
    UiTreeQueryFpsFrame(t, ms0 + (t - t0) * 1000);
    t += 1.0 / hz;
  }
  return t;
}

TEST(fps_measures_steady_vsync) {
  UiTreeQueryFpsReset();
  UiTreeQueryFpsSetRefreshRate(60);
  frames(60, 121, 100.0, 1e12);
  CHECK(std::fabs(UiTreeQueryFpsCurrent() - 60) < 0.2);
  UiTreeQueryFpsReset();
  UiTreeQueryFpsSetRefreshRate(120);
  frames(120, 241, 5.0, 1e12);
  CHECK(std::fabs(UiTreeQueryFpsCurrent() - 120) < 0.2);
  CHECK_EQ(UiTreeQueryFpsNeedsFrames(), 0);
}

TEST(fps_records_samples_dropped_frames_and_summary) {
  UiTreeQueryFpsReset();
  UiTreeQueryFpsSetRefreshRate(60);
  const double ms0 = 1.7e12;
  Json started = fps(R"({"action":"start","interval":500})", ms0);
  std::string id = str(at(&started, {"recording", "id"}));
  CHECK_EQ(id, "fps-1");
  CHECK_EQ(UiTreeQueryFpsNeedsFrames(), 1);
  double t = frames(60, 120, 10.0, ms0);              // 2 s at a full 60 fps
  t = frames(60, 120, t, ms0 + 2000, 2);               // 2 s where every second vsync is missed: 30 fps
  Json read = fps(R"({"action":"read"})", ms0 + 4000);
  CHECK_EQ(str(at(&read, {"recording", "status"})), "recording");
  Json stopped = fps("{\"action\":\"stop\",\"id\":\"" + id + "\"}", ms0 + 4000);
  const Json *rec = stopped.get("recording");
  CHECK_EQ(str(at(rec, {"status"})), "stopped");
  CHECK_EQ(num(at(rec, {"frames"})), 180);
  CHECK(num(at(rec, {"dropped"})) >= 58 && num(at(rec, {"dropped"})) <= 61);
  CHECK(num(at(rec, {"maxFps"})) >= 59 && num(at(rec, {"maxFps"})) <= 61);
  CHECK(num(at(rec, {"minFps"})) >= 29 && num(at(rec, {"minFps"})) <= 31);
  CHECK(num(at(rec, {"low1Fps"})) <= 31);
  CHECK_EQ(num(at(rec, {"expiresAt"})), ms0 + 4000 + 30 * 60 * 1000);
  auto samples = at(rec, {"samples"});
  CHECK(samples && samples->a.size() >= 7 && samples->a.size() <= 9);
  for (auto &s : samples->a) CHECK(num(s.get("t")) > ms0 && num(s.get("fps")) > 0);
  CHECK_EQ(UiTreeQueryFpsNeedsFrames(), 0);
}

TEST(fps_keeps_stopped_recordings_for_30_minutes) {
  UiTreeQueryFpsReset();
  const double ms0 = 1.7e12;
  fps(R"({"action":"start"})", ms0);
  frames(60, 30, 1.0, ms0);
  fps(R"({"action":"stop"})", ms0 + 1000);
  CHECK(!fps(R"({"action":"read","id":"fps-1"})", ms0 + 1000 + 29 * 60 * 1000).get("error"));
  CHECK_EQ(UiTreeQueryFpsPurge(ms0 + 1000 + 29 * 60 * 1000), 1);
  CHECK_EQ(UiTreeQueryFpsPurge(ms0 + 1000 + 30 * 60 * 1000), 0);
  CHECK(fps(R"({"action":"read","id":"fps-1"})", ms0 + 1000 + 30 * 60 * 1000).get("error"));
}

TEST(fps_stops_recordings_after_30_minutes) {
  UiTreeQueryFpsReset();
  const double ms0 = 1.7e12;
  fps(R"({"action":"start","interval":10000})", ms0);
  UiTreeQueryFpsFrame(1.0, ms0);
  UiTreeQueryFpsFrame(1.0 + 1800.0, ms0 + 30 * 60 * 1000);
  Json r = fps(R"({"action":"read","id":"fps-1"})", ms0 + 30 * 60 * 1000 + 1);
  CHECK_EQ(str(at(&r, {"recording", "status"})), "stopped");
  CHECK_EQ(str(at(&r, {"recording", "stopReason"})), "max-duration");
}

TEST(fps_pause_is_not_counted_as_dropped) {
  UiTreeQueryFpsReset();
  UiTreeQueryFpsSetRefreshRate(60);
  const double ms0 = 1.7e12;
  fps(R"({"action":"start"})", ms0);
  double t = frames(60, 60, 1.0, ms0);
  UiTreeQueryFpsPause();
  frames(60, 60, t + 10, ms0 + 11000);
  Json r = fps(R"({"action":"stop"})", ms0 + 12000);
  CHECK_EQ(num(at(&r, {"recording", "dropped"})), 0);
  CHECK_EQ(num(at(&r, {"recording", "frames"})), 120);
}

TEST(fps_rejects_bad_commands_and_input) {
  UiTreeQueryFpsReset();
  CHECK_EQ(str(fps(R"({"action":"stop"})", 1).get("error")), "no running recording");
  CHECK(fps(R"({"action":"explode"})", 1).get("error"));
  CHECK(fps("not json", 1).get("fps"));
  CHECK(fps("", NAN).get("recordings"));
  UiTreeQueryFpsFrame(NAN, 1);
  UiTreeQueryFpsFrame(1, INFINITY);
  UiTreeQueryFpsFrame(5, 1);
  UiTreeQueryFpsFrame(4, 2);  // time going backwards restarts the window instead of counting
  for (int i = 0; i < 100; i++) UiTreeQueryFpsFrame(10 + i * 1e-9, 3);  // duplicate timestamps
  CHECK(UiTreeQueryFpsCurrent() <= 2000);
  UiTreeQueryFpsSetRefreshRate(NAN);
  UiTreeQueryFpsSetRefreshRate(-5);
  CHECK(std::isfinite(UiTreeQueryFpsCurrent()));
  for (int i = 0; i < 20; i++) CHECK(fps(R"({"action":"start","interval":-5})", 1).get("recording"));
  CHECK_EQ(str(fps(R"({"action":"start"})", 1).get("error")), "too many recordings are running");
  Json list = fps(R"({"action":"list"})", 1);
  CHECK_EQ(list.get("recordings")->a.size(), 20u);
  CHECK_EQ(num(at(&list.get("recordings")->a[0], {"intervalMs"})), 50);
}

// ---------------------------------------------------------------------------------------------
// frames

Json framesCmd(const std::string &params, double nowMs, double nowMono) {
  char *out = UiTreeQueryFramesCommand(params.c_str(), nowMs, nowMono);
  Json j = Json::parse(out ? out : "");
  UiTreeQueryFree(out);
  CHECK(j.isObj());
  return j;
}

// One Android FrameMetrics row: starts at `startS` (monotonic seconds), `totalMs` long, `drawMs` of it in draw.
void androidFrame(double startS, double totalMs, double drawMs, double deadlineMs = 8.333) {
  double ns = 1e6;
  double v[14] = {startS * 1e9, startS * 1e9 + 0.1 * ns, totalMs * ns, deadlineMs * ns, 0.2 * ns, 0.1 * ns, 0.5 * ns,
                  0.3 * ns, drawMs * ns, 0.2 * ns, 0.5 * ns, 0.4 * ns, 1.0 * ns, 0};
  UiTreeQueryFramesAdd(2, v, 14, 0);
}

TEST(frames_records_raw_rows_in_epoch_time_while_running) {
  UiTreeQueryFramesReset();
  UiTreeQueryFpsReset();
  UiTreeQueryFramesSetRefreshRate(120);
  const double ms0 = 1.7e12;
  androidFrame(100.2, 5, 1);  // before any recording: dropped
  CHECK_EQ(UiTreeQueryFramesRunning(), 0);
  Json started = framesCmd(R"({"action":"start"})", ms0, 100.0);
  CHECK_EQ(str(at(&started, {"recording", "id"})), "frames-1");
  CHECK_EQ(UiTreeQueryFramesRunning(), 1);
  CHECK_EQ(UiTreeQueryFpsNeedsFrames(), 1);  // the iOS display link keeps running for it
  androidFrame(99.9, 5, 1);    // began before the start: not part of the window
  androidFrame(100.5, 5, 1);
  androidFrame(100.6, 20, 15);
  double ios[3] = {100.7, 100.708, 0};
  UiTreeQueryFramesAdd(1, ios, 3, 0);  // another kind than the recording's: ignored
  double bad[14] = {NAN};
  UiTreeQueryFramesAdd(2, bad, 14, 0);
  UiTreeQueryFramesAdd(2, bad, 3, 0);
  Json stopped = framesCmd(R"({"action":"stop"})", ms0 + 1000, 101.0);
  CHECK_EQ(UiTreeQueryFramesRunning(), 0);
  const Json *rec = stopped.get("recording");
  CHECK_EQ(str(rec->get("source")), "android-framemetrics");
  CHECK_EQ(num(rec->get("frameCount")), 2);
  CHECK_EQ(num(rec->get("refreshHz")), 120);
  CHECK_EQ(rec->get("fields")->a.size(), 14u);
  const Json &row = rec->get("frames")->a[0];
  CHECK(std::fabs(row.a[0].n - (ms0 + 500)) < 0.01);
  CHECK(std::fabs(row.a[2].n - 5) < 1e-9);
  CHECK(std::fabs(row.a[3].n - 8.333) < 1e-9);
  androidFrame(101.5, 5, 1);  // after the stop
  Json read = framesCmd(R"({"action":"read","id":"frames-1"})", ms0 + 2000, 102.0);
  CHECK_EQ(num(at(&read, {"recording", "frameCount"})), 2);
  CHECK_EQ(str(framesCmd(R"({"action":"stop"})", ms0, 1).get("error")), "no running frames recording");
  CHECK(framesCmd(R"({"action":"explode"})", ms0, 1).get("error"));
  CHECK(framesCmd("not json", ms0, 1).get("recordings"));
  for (int i = 0; i < 10; i++) CHECK(framesCmd(R"({"action":"start"})", ms0, 1).get("recording"));
  CHECK_EQ(str(framesCmd(R"({"action":"start"})", ms0, 1).get("error")), "too many recordings are running");
  CHECK_EQ(UiTreeQueryFramesPurge(ms0 + 11 * 60 * 1000.0), 10);  // past 10 minutes: stopped, kept
  CHECK_EQ(UiTreeQueryFramesRunning(), 0);
  CHECK_EQ(UiTreeQueryFramesPurge(ms0 + 42 * 60 * 1000.0), 0);
  UiTreeQueryFramesReset();
}

TEST(frames_analysis_android_counts_janky_frames_by_deadline_and_names_the_stage) {
  UiTreeQueryFramesReset();
  UiTreeQueryFramesSetRefreshRate(120);
  const double ms0 = 1.7e12;
  framesCmd(R"({"action":"start"})", ms0, 100.0);
  for (int i = 0; i < 97; i++) androidFrame(100.01 + i * 0.00833, 5, 1);
  for (int i = 0; i < 3; i++) androidFrame(101 + i * 0.1, 20, 15);  // 2 vsyncs missed each, in draw
  Json stopped = framesCmd(R"({"action":"stop"})", ms0 + 2000, 102.0);
  Json r = uitq::frames::analyze(*stopped.get("recording"));
  CHECK_EQ(num(r.get("frames")), 100);
  CHECK_EQ(num(r.get("janky")), 3);
  CHECK_EQ(num(r.get("jankyPct")), 3);
  CHECK_EQ(num(r.get("missedVsyncs")), 6);
  CHECK_EQ(num(at(&r, {"frameMs", "p50"})), 5);
  CHECK_EQ(num(at(&r, {"frameMs", "max"})), 20);
  CHECK_EQ(num(r.get("budgetMs")), 8.33);
  CHECK_EQ(str(r.get("slowestStage")), "draw");
  const Json *worst = r.get("worst");
  CHECK_EQ(worst->a.size(), 3u);
  CHECK_EQ(str(worst->a[0].get("stage")), "draw");
  CHECK_EQ(num(worst->a[0].get("atMs")), 1000);
  CHECK_EQ(num(worst->a[0].get("missed")), 2);
  CHECK(std::fabs(num(r.get("hitchMsPerS")) - 3 * (20 - 8.333) / 2) < 0.01);
  UiTreeQueryFramesReset();
}

TEST(frames_analysis_names_no_stage_that_does_not_explain_the_time_and_counts_vsyncs_not_deadlines) {
  Json rec = Json::parse(R"({"source":"android-framemetrics","refreshHz":120,"startedAt":0,"durationMs":1000,"frames":[
    [100,100,45,33.333,0,0,0,0,0,0,0,0,0,0],
    [200,200,5,8.333,0.2,0.1,0.5,0.3,1,0.2,0.5,0.4,0,0]]})");
  Json r = uitq::frames::analyze(rec);
  CHECK_EQ(num(r.get("janky")), 1);
  CHECK_EQ(num(r.get("missedVsyncs")), 2);  // 11.7 ms past a 33.3 ms deadline at 120 Hz: two vsyncs, not one deadline
  CHECK(!r.get("slowestStage"));
  CHECK(r.get("stagesUnexplained"));
  CHECK(r.get("gpuReported") && !r.get("gpuReported")->b);
  CHECK(!r.get("worst")->a[0].get("stage"));
}

TEST(frames_recorder_keeps_the_start_clock_and_stops_at_its_duration_cap) {
  UiTreeQueryFramesReset();
  const double ms0 = 1.7e12;
  framesCmd(R"({"action":"start"})", ms0, 100.0);
  androidFrame(100.5, 5, 1);
  // Read with the wall clock stepped 2 minutes ahead of the monotonic one: the rows keep the start's clock.
  Json read = framesCmd(R"({"action":"read"})", ms0 + 120e3, 101.0);
  CHECK(std::fabs(at(&read, {"recording"})->get("frames")->a[0].a[0].n - (ms0 + 500)) < 0.01);
  androidFrame(100.0 + 601, 5, 1);  // past 10 minutes of frames: the recording stops
  CHECK_EQ(UiTreeQueryFramesRunning(), 0);
  Json list = framesCmd(R"({"action":"list"})", ms0 + 601e3, 701.0);
  // A stop asked at untilMono keeps the frames that began before it, drops later ones.
  framesCmd(R"({"action":"start"})", ms0 + 700e3, 800.0);
  Json both = framesCmd(R"({"action":"start"})", ms0 + 700e3, 800.0);
  CHECK_EQ(str(&both.get("alsoRunning")->a[0]), "frames-2");
  androidFrame(800.1, 5, 1);
  double late[14] = {800.3e9, 800.3e9, 5e6, 8.333e6, 0, 0, 0, 0, 1e6, 0, 0, 0, 0, 0};
  UiTreeQueryFramesAdd(2, late, 14, 3);  // began after the stop was asked, with 3 lost reports
  Json st = framesCmd(R"({"action":"stop","id":"frames-3","untilMono":800.2})", ms0 + 700.5e3, 800.5);
  CHECK_EQ(num(at(&st, {"recording", "frameCount"})), 1);
  CHECK(std::fabs(num(at(&st, {"recording", "durationMs"})) - 200) < 0.5);
  CHECK(!at(&st, {"recording"})->get("lostReports"));  // lost with the frames left out: not counted
  CHECK_EQ(str(at(&list.get("recordings")->a[0], {"stopReason"})), "max-duration");
  CHECK_EQ(num(at(&list.get("recordings")->a[0], {"frameCount"})), 1);
  UiTreeQueryFramesReset();
}

TEST(frames_analysis_ios_counts_missed_vsyncs_and_skips_background_pauses) {
  const double p = 1000.0 / 120;
  Json rec = Json::object();
  rec.set("source", Json::string("ios-displaylink"));
  rec.set("refreshHz", Json::number(120));
  rec.set("startedAt", Json::number(0));
  rec.set("durationMs", Json::number(10000));
  Json rows = Json::array();
  double t = 0;
  auto add = [&](double at, int resumed = 0) {
    Json row = Json::array();
    row.push(Json::number(at));
    row.push(Json::number(at + p));
    row.push(Json::number(resumed));
    rows.push(std::move(row));
  };
  for (int i = 0; i < 50; i++, t += p) add(t);
  t += 3 * p;  // three vsyncs without a callback: one frame of 4 periods
  for (int i = 0; i < 50; i++, t += p) add(t);
  add(t, 1);  // a callback while already in the background, before the app is suspended
  t += 6000;  // backgrounded: the next callback is marked as the first after the background
  add(t, 1);
  t += p;
  for (int i = 0; i < 9; i++, t += p) add(t);
  rec.set("frames", std::move(rows));
  Json r = uitq::frames::analyze(rec);
  CHECK_EQ(num(r.get("pauses")), 1);
  // Hitch time over the recorded frames only, not the background pause: 3 periods in about 0.93 s.
  CHECK(std::fabs(num(r.get("hitchMsPerS")) - 3 * p / (107 * p + 4 * p) * 1000) < 0.1);
  CHECK_EQ(num(r.get("frames")), 108);  // the marked rows are one pause, not frames
  CHECK_EQ(num(r.get("janky")), 1);
  CHECK_EQ(num(r.get("missedVsyncs")), 3);
  CHECK_EQ(num(r.get("budgetMs")), 8.33);
  CHECK(!r.get("stages"));
  CHECK_EQ(num(at(&r, {"worst"})->a[0].get("missed")), 3);
  // Half a period of jitter is not a missed frame.
  Json jitter = Json::object();
  jitter.set("source", Json::string("ios-displaylink"));
  Json jr = Json::array();
  for (int i = 0; i < 10; i++) {
    Json row = Json::array();
    double at = i * p + (i % 2 ? 0.4 * p : 0);
    row.push(Json::number(at));
    row.push(Json::number(at + p));
    jr.push(std::move(row));
  }
  jitter.set("frames", std::move(jr));
  CHECK_EQ(num(uitq::frames::analyze(jitter).get("janky")), 0);
  // A 6 s gap without the background mark is the main thread hanging: one janky frame, not a pause.
  Json hang = Json::parse(R"({"source":"ios-displaylink","frames":[[0,8.333,0],[8.333,16.667,0],[6008.333,6016.667,0],[6016.667,6025,0]]})");
  Json hr = uitq::frames::analyze(hang);
  CHECK(!hr.get("pauses"));
  CHECK_EQ(num(hr.get("janky")), 1);
  CHECK_EQ(num(at(&hr, {"frameMs", "max"})), 6000);
  // A recording that starts in the background: its return is still one pause.
  Json bg = Json::parse(R"({"source":"ios-displaylink","frames":[[0,8.333,1],[7000,7008.333,1],[7008.333,7016.667,0]]})");
  CHECK_EQ(num(uitq::frames::analyze(bg).get("pauses")), 1);
  CHECK_EQ(num(uitq::frames::analyze(bg).get("frames")), 1);
  // A rate change (120 → 60 Hz) is not a missed frame.
  Json change = Json::object();
  change.set("source", Json::string("ios-displaylink"));
  Json cr = Json::array();
  double ct = 0;
  for (int i = 0; i < 20; i++) {
    double per = i < 10 ? p : 2 * p;
    Json row = Json::array();
    row.push(Json::number(ct));
    row.push(Json::number(ct + per));
    cr.push(std::move(row));
    ct += per;
  }
  change.set("frames", std::move(cr));
  CHECK_EQ(num(uitq::frames::analyze(change).get("janky")), 0);
  // Garbage is an empty report, not a crash.
  CHECK_EQ(num(uitq::frames::analyze(Json::parse("[1,2]")).get("frames")), 0);
  Json junk = Json::parse(R"({"source":"android-framemetrics","frames":[[1],"x",[1,2,3,4,5,6,7,8,9,10,11,12,13,14]]})");
  CHECK_EQ(num(uitq::frames::analyze(junk).get("frames")), 1);
}

} // namespace

// ---- trace recorder ---------------------------------------------------------------------------------

namespace tr = uitq::trace;

Json traceCmd(const std::string &json) {
  char *out = UiTreeQueryTraceCommand(json.c_str(), 1e12);
  Json j = Json::parse(out ? out : "null");
  UiTreeQueryFree(out);
  return j;
}

const Json *findSeries(const Json &dump, const std::string &name) {
  const Json *list = dump.get("series");
  if (!list) return nullptr;
  for (auto &s : list->a) if (s.get("name") && s.get("name")->s == name) return &s;
  return nullptr;
}

bool hasFinding(const Json &dump, const std::string &kind) {
  const Json *f = dump.get("findings");
  if (!f) return false;
  for (auto &x : f->a) if (x.get("kind") && x.get("kind")->s == kind) return true;
  return false;
}

tr::Event ev(double t, uint8_t kind, const std::string &name, std::vector<std::pair<std::string, double>> nums, uint8_t thread = tr::TMain) {
  tr::Event e;
  e.t = t;
  e.kind = kind;
  e.name = name;
  e.thread = thread;
  for (auto &[k, v] : nums) {
    tr::Value val;
    val.type = tr::FNum;
    val.num = v;
    e.fields.emplace_back(k, val);
  }
  return e;
}

tr::Value str(const std::string &s) {
  tr::Value v;
  v.type = tr::FStr;
  v.str = s;
  return v;
}

std::vector<double> vsyncs(double from, double to, double interval, std::vector<double> skip = {}) {
  std::vector<double> v;
  for (double t = from; t <= to + 1e-9; t += interval) {
    bool s = false;
    for (double k : skip) if (std::fabs(k - t) < interval / 2) s = true;
    if (!s) v.push_back(t);
  }
  return v;
}

TEST(trace_append_decode_and_keep_first_overflow) {
  tr::reset();
  int h = tr::start("t1", Json::parse(R"J({"capacity":256})J"));
  CHECK(h >= 0);
  CHECK_EQ(tr::find("t1", 2), h);
  CHECK_EQ(tr::find("nope", 4), -1);
  CHECK_EQ(tr::start("t1", Json::object()), h);  // idempotent while running
  uint32_t k = tr::intern("y", 1);
  for (int i = 0; i < 300; i++) {
    tr::Payload p;
    p.num(k, i);
    tr::append(h, tr::KLog, tr::intern("sheet", 5), p);
  }
  Json d = traceCmd(R"J({"action":"dump","tag":"t1","raw":true,"limit":3})J");
  CHECK_EQ(d.get("entries")->n, 256);
  CHECK_EQ(d.get("lost")->n, 44);
  CHECK_EQ(d.get("events")->a.size(), size_t(3));
  CHECK_EQ(d.get("events")->a[0].get("data")->get("y")->n, 0);
  CHECK_EQ(d.get("events")->a[0].get("kind")->s, "log");
  CHECK(hasFinding(d, "lost-entries"));
  const Json *s = findSeries(d, "log:sheet.y");
  CHECK(s && s->get("last")->n == 255);
}

TEST(trace_appends_racing_a_restart_with_another_capacity_stay_in_bounds) {
  // Writers on other threads while the same tag is stopped and started again with a different
  // capacity: a writer must never pair the old buffer with the new capacity (under ASan: no overflow).
  tr::reset();
  std::atomic<bool> done{false};
  uint32_t key = tr::intern("v", 1), name = tr::intern("race", 4);
  std::vector<std::thread> writers;
  for (int w = 0; w < 3; w++) {
    writers.emplace_back([&] {
      while (!done.load()) {
        int h = tr::find("race", 4);
        tr::Payload p;
        for (int k = 0; k < 20; k++) p.num(key, k);
        for (int i = 0; i < 50; i++) tr::append(h, tr::KLog, name, p);
      }
    });
  }
  auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
  for (int i = 0; std::chrono::steady_clock::now() < until; i++) {
    tr::start("race", Json::parse(i % 2 ? R"J({"capacity":256,"keep":"last"})J" : R"J({"capacity":65536,"keep":"last"})J"));
    tr::stop("race");
  }
  done = true;
  for (auto &t : writers) t.join();
  CHECK(true);
}

TEST(trace_dump_analysis_does_not_hold_the_registry_lock) {
  // A dump of a large recording while the main thread keeps sampling (which takes the registry lock
  // on each frame): the sampler's calls must not wait for the analysis.
  tr::reset();
  int h = tr::start("big", Json::parse(R"J({"capacity":262144,"keep":"last"})J"));
  uint32_t k = tr::intern("x", 1), name = tr::intern("box", 3);
  for (int i = 0; i < 200000; i++) {
    tr::Payload p;
    p.num(k, i % 300);
    tr::append(h, tr::KLog, name, p);
  }
  std::atomic<bool> dumping{true};
  double longest = 0;
  std::thread sampler([&] {
    while (dumping.load()) {
      auto t0 = std::chrono::steady_clock::now();
      Json st = traceCmd(R"J({"action":"list"})J");  // takes the registry lock, as the sampler does
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      longest = std::max(longest, ms);
    }
  });
  auto t0 = std::chrono::steady_clock::now();
  Json d = traceCmd(R"J({"action":"dump","tag":"big"})J");
  double dumpMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  dumping = false;
  sampler.join();
  CHECK(d.get("ok") && d.get("ok")->b);
  CHECK(longest < std::max(100.0, dumpMs * 0.6));  // never waited out the analysis (it held the lock ~90% of the dump)
  tr::stop("big");
}

TEST(trace_keep_last_ring_and_long_payloads) {
  tr::reset();
  int h = tr::start("ring", Json::parse(R"J({"capacity":256,"keep":"last"})J"));
  uint32_t k = tr::intern("v", 1);
  for (int i = 0; i < 1000; i++) {
    tr::Payload p;
    p.num(k, i);
    tr::append(h, tr::KLog, tr::intern("n", 1), p);
  }
  // 30 fields span three slots and stay one event.
  tr::Payload big;
  std::vector<std::string> keys;
  for (int i = 0; i < 30; i++) keys.push_back("f" + std::to_string(i));
  for (int i = 0; i < 30; i++) big.num(tr::intern(keys[i].data(), keys[i].size()), i);
  const char *colour = "rgba(255, 0, 0, 0.5)";
  big.string(tr::intern("c", 1), colour, std::strlen(colour));
  tr::append(h, tr::KLog, tr::intern("big", 3), big);
  Json d = traceCmd(R"J({"action":"dump","tag":"ring","raw":true,"limit":1000})J");
  const auto &events = d.get("events")->a;
  CHECK(!events.empty());
  CHECK_EQ(events.back().get("name")->s, "big");
  CHECK_EQ(events.back().get("data")->o.size(), size_t(31));
  CHECK_EQ(events.back().get("data")->get("c")->s, colour);
  // Oldest kept log entry is newer than the first ones written.
  CHECK(events.front().get("data")->get("v")->n > 700);
}

TEST(trace_stop_clear_list_and_errors) {
  tr::reset();
  CHECK_EQ(traceCmd(R"J({"action":"start"})J").get("ok")->b, false);
  Json st = traceCmd(R"J({"action":"start","tag":"a","max":5000})J");
  CHECK(st.get("ok")->b);
  int h = tr::find("a", 1);
  CHECK(tr::anyRunning());
  traceCmd(R"J({"action":"stop","tag":"a"})J");
  CHECK(!tr::anyRunning());
  tr::Payload p;
  CHECK(!tr::append(h, tr::KMark, 1, p));  // stopped
  Json l = traceCmd(R"J({"action":"list"})J");
  CHECK_EQ(l.get("recordings")->a.size(), size_t(1));
  CHECK_EQ(l.get("recordings")->a[0].get("stopReason")->s, "stopped");
  // Restarting the same tag gives a new generation; the old handle no longer writes.
  int h2 = tr::start("a", Json::object());
  CHECK(h2 != h);
  CHECK(!tr::append(h, tr::KMark, 1, p));
  CHECK(tr::append(h2, tr::KMark, 1, p));
  CHECK_EQ(traceCmd(R"J({"action":"clear"})J").get("cleared")->n, 1);
  CHECK_EQ(traceCmd(R"J({"action":"dump","tag":"a"})J").get("ok")->b, false);
  CHECK_EQ(traceCmd(R"J({"action":"watch","tag":"zzz","ids":["x"]})J").get("ok")->b, false);
}

TEST(trace_max_duration_stops_recording) {
  tr::reset();
  int h = tr::start("short", Json::parse(R"J({"max":50})J"));
  std::this_thread::sleep_for(std::chrono::milliseconds(70));
  tr::Payload p;
  CHECK(!tr::append(h, tr::KMark, 1, p));
  Json l = traceCmd(R"J({"action":"list"})J");
  CHECK_EQ(l.get("recordings")->a[0].get("stopReason")->s, "max-duration");
}

TEST(trace_concurrent_writers) {
  tr::reset();
  int h = tr::start("mt", Json::parse(R"J({"capacity":65536})J"));
  std::vector<std::thread> ts;
  for (int t = 0; t < 4; t++) {
    ts.emplace_back([h, t] {
      uint32_t k = tr::intern("i", 1), n = tr::intern(("w" + std::to_string(t)).c_str(), 2);
      for (int i = 0; i < 5000; i++) {
        tr::Payload p;
        p.num(k, i);
        tr::append(h, tr::KLog, n, p);
      }
    });
  }
  for (auto &t : ts) t.join();
  Json d = traceCmd(R"J({"action":"dump","tag":"mt"})J");
  CHECK_EQ(d.get("entries")->n, 20000);
  CHECK_EQ(d.get("lost")->n, 0);
  for (int t = 0; t < 4; t++) {
    const Json *s = findSeries(d, "log:w" + std::to_string(t) + ".i");
    CHECK(s && s->get("samples")->n == 5000 && s->get("last")->n == 4999);
  }
}

TEST(trace_watch_resolve_samples_only_changes) {
  tr::reset();
  traceCmd(R"J({"action":"start","tag":"w","watch":{"ids":["box*"],"props":["opacity","transform"]}})J");
  unsigned props = 0;
  CHECK_EQ(UiTreeQueryTraceResolve("other", &props), -1);
  int idx = UiTreeQueryTraceResolve("box-1", &props);
  CHECK(idx >= 0);
  CHECK_EQ(props, unsigned(tr::POpacity | tr::PTransform));
  double v[tr::SCount];
  for (double &x : v) x = std::nan("");
  v[tr::SOpacity] = 0.5;
  v[tr::STy] = 10;
  v[tr::SX] = 99;  // frame not requested: not stored
  UiTreeQueryTraceSample(idx, v);
  UiTreeQueryTraceSample(idx, v);  // unchanged: skipped
  v[tr::SOpacity] = 0.6;
  UiTreeQueryTraceSample(idx, v);
  UiTreeQueryTraceNativeEvent(idx, "ca-animation", R"J({"keyPath":"opacity","duration":0.25})J");
  Json d = traceCmd(R"J({"action":"dump","tag":"w","raw":true})J");
  CHECK_EQ(d.get("entries")->n, 3);
  const Json *s = findSeries(d, "view:box-1.opacity");
  CHECK(s && s->get("samples")->n == 2);
  CHECK(findSeries(d, "view:box-1.x") == nullptr);
  CHECK_EQ(d.get("nativeEvents")->a[0].get("data")->get("keyPath")->s, "opacity");
  char *pat = UiTreeQueryTracePatterns();
  CHECK(std::string(pat).find("box*") != std::string::npos);
  UiTreeQueryFree(pat);
  unsigned before = UiTreeQueryTraceWatchVersion();
  traceCmd(R"J({"action":"stop"})J");
  CHECK(UiTreeQueryTraceWatchVersion() != before);
}

TEST(trace_analysis_linear_and_pacing) {
  tr::Decoded d;
  d.refreshHz = 60;
  double iv = 1000.0 / 60;
  d.vsyncMs = vsyncs(0, 600, iv);
  d.durationMs = 600;
  d.events.push_back(ev(0, tr::KStyle, "box", {{"opacity", 0}}));
  for (int i = 1; i <= 18; i++) d.events.push_back(ev(100 + i * iv, tr::KStyle, "box", {{"opacity", i / 18.0}}));
  Json a = tr::analyze(d);
  const Json *s = findSeries(a, "style:box.opacity");
  CHECK(s != nullptr);
  const Json &seg = s->get("segments")->a.at(0);
  CHECK_EQ(seg.get("curve")->s, "linear");
  CHECK_EQ(seg.get("dropped")->n, 0);
  CHECK(std::fabs(seg.get("fps")->n - 60) < 0.5);
  CHECK(std::fabs(seg.get("durationMs")->n - 300) < 0.5);
  CHECK_EQ(seg.get("from")->n, 0);
  CHECK_EQ(seg.get("to")->n, 1);
  CHECK_EQ(seg.get("overshoot")->n, 0);
  CHECK(seg.get("stalls") == nullptr);
  CHECK(seg.get("settled") == nullptr);
  CHECK(!hasFinding(a, "still-moving"));
  CHECK(std::fabs(a.get("frames")->get("avgFps")->n - 60) < 0.5);
  // Cut off mid-motion: flagged as unsettled.
  d.durationMs = 420;
  Json cut = tr::analyze(d);
  CHECK(findSeries(cut, "style:box.opacity")->get("segments")->a.at(0).get("settled") != nullptr);
  CHECK(hasFinding(cut, "still-moving"));
}

TEST(trace_analysis_spring_stall_and_drops) {
  tr::Decoded d;
  d.refreshHz = 120;
  double iv = 1000.0 / 120;
  // A vsync gap of 50 ms (dropped frames) around t=200.
  d.vsyncMs = vsyncs(0, 1000, iv, {191.6, 200, 208.3, 216.6, 225});
  for (int i = 0; i <= 80; i++) {
    double t = i * iv;
    double x = t / 1000.0;
    double v = 1 - std::exp(-6 * x) * std::cos(18 * x);  // underdamped spring 0 -> 1
    bool skipped = t > 400 && t < 450;                    // frames delivered, value not updated
    bool dropped = t > 190 && t < 230;
    if (!skipped && !dropped) d.events.push_back(ev(t, tr::KStyle, "sheet", {{"translateY", v * 300}}));
  }
  Json a = tr::analyze(d);
  const Json *s = findSeries(a, "style:sheet.translateY");
  CHECK(s != nullptr);
  const Json &seg = s->get("segments")->a.at(0);
  CHECK(seg.get("curve")->s.rfind("spring", 0) == 0);
  CHECK(seg.get("overshoot")->n > 0.05);
  CHECK(seg.get("dropped")->n >= 4);
  const Json *stalls = seg.get("stalls");
  CHECK(stalls && stalls->get("causes")->get("ui-update-skipped") && stalls->get("causes")->get("frame-dropped"));
  CHECK(hasFinding(a, "dropped-frames"));
  CHECK(hasFinding(a, "stall"));
}

TEST(trace_float_noise_and_a_rotating_frame_are_not_animations) {
  // finance-sample's an-spin (Android): a linear withRepeat rotation, its width fixed at 50 but read
  // back from the matrix as 50.0000001 now and then, scaleX 1 as 1.0000001; its frame (the bounding
  // box of the turning square) grows and shrinks with the angle.
  tr::Decoded d;
  d.refreshHz = 60;
  d.durationMs = 2000;
  d.pixel = 1.0 / 3;
  double iv = 1000.0 / 60;
  d.vsyncMs = vsyncs(0, 2000, iv);
  for (int i = 0; i * iv <= 2000; i++) {
    double t = i * iv, deg = std::fmod(t * 0.36, 360), rad = deg * 3.14159265358979 / 180;
    double box = 50 * (std::fabs(std::cos(rad)) + std::fabs(std::sin(rad)));
    double noise = i % 7 == 3 ? 1e-7 : 0;
    d.events.push_back(ev(t, tr::KSample, "an-spin", {{"rotate", deg}, {"scaleX", 1 + noise}, {"x", 100 - (box - 50) / 2}, {"width", box}}));
  }
  Json a = tr::analyze(d);
  auto series = [&](const char *name) -> const Json * {
    for (auto &x : a.get("series")->a) if (str(x.get("name")) == name) return &x;
    return nullptr;
  };
  CHECK(series("view:an-spin.scaleX") == nullptr || series("view:an-spin.scaleX")->get("segments")->a.empty());
  const Json *w = series("view:an-spin.width");
  CHECK(w && !w->get("segments")->a.empty());
  if (w) for (auto &sg : w->get("segments")->a) {
    CHECK_EQ(str(sg.get("curve")), "follows-rotation");
    CHECK_EQ(num(sg.get("overshoot")), 0);
  }
}

TEST(trace_finds_stalls_where_a_js_value_freezes_and_catches_up) {
  // finance-sample's an-jank: the JS thread busy-waits 100 ms every 250 ms while an-js's opacity runs
  // on the JS driver; the rendered view holds ~6 frames, then catches up. Frames keep coming (the UI
  // thread is free): each freeze is a stall. Opacity is not on the pixel grid.
  tr::Decoded d;
  d.refreshHz = 60;
  d.durationMs = 2000;
  d.pixel = 1.0 / 3;
  double iv = 1000.0 / 60;
  d.vsyncMs = vsyncs(0, 2000, iv);
  for (double t = 100; t <= 1900; t += iv) {
    double phase = std::fmod(t - 100, 250);
    if (phase >= 100 && phase < 200) continue;  // blocked: the view keeps its value
    d.events.push_back(ev(t, tr::KSample, "an-js", {{"opacity", 1 - 0.8 * (t - 100) / 1800}}));
  }
  Json a = tr::analyze(d);
  const Json *series = nullptr;
  for (auto &x : a.get("series")->a) if (str(x.get("name")) == "view:an-js.opacity") series = &x;
  CHECK(series && series->get("segments")->a.size() == 1);
  double count = series && !series->get("segments")->a.empty() ? num(at(&series->get("segments")->a[0], {"stalls", "count"})) : 0;
  CHECK(count >= 6);  // seven freezes; the first may sit at the start
  bool finding = false;
  for (auto &f : a.get("findings")->a) finding = finding || str(f.get("kind")) == "stall";
  CHECK(finding);
}

TEST(trace_analysis_declared_vs_rendered) {
  tr::Decoded d;
  d.refreshHz = 60;
  d.durationMs = 800;
  double iv = 1000.0 / 60;
  d.vsyncMs = vsyncs(0, 800, iv);
  d.watched = {"card", "ghost"};
  d.events.push_back(ev(0, tr::KSample, "card", {{"opacity", 0}}));
  d.events.push_back(ev(0, tr::KStyle, "card", {{"opacity", 0}}));
  for (int i = 1; i <= 12; i++) {
    d.events.push_back(ev(100 + i * iv, tr::KStyle, "card", {{"opacity", i / 12.0}}));
    d.events.push_back(ev(100 + (i + 2) * iv, tr::KSample, "card", {{"opacity", i / 12.0}}));  // 2 frames late
  }
  // ghost: declared change never reaches the screen.
  d.events.push_back(ev(0, tr::KStyle, "ghost", {{"opacity", 1}}));
  for (int i = 1; i <= 6; i++) d.events.push_back(ev(100 + i * iv, tr::KStyle, "ghost", {{"opacity", 1 - i / 12.0}}));
  Json a = tr::analyze(d);
  const Json *joins = a.get("joins");
  CHECK(joins && joins->a.size() == 1);
  const Json &j = joins->a[0];
  CHECK(j.get("applied")->b);
  double lag = j.get("lag")->a.at(0).get("lagFrames")->n;
  CHECK(lag > 1.5 && lag < 2.5);
  CHECK(hasFinding(a, "no-visible-change"));
  // Rendered stops short of the declared value.
  d.events.push_back(ev(400, tr::KSample, "card", {{"opacity", 0.5}}));
  CHECK(hasFinding(tr::analyze(d), "not-applied"));
}

TEST(trace_analysis_motion_underway_at_first_sample) {
  tr::Decoded d;
  d.refreshHz = 60;
  d.durationMs = 1000;
  double iv = 1000.0 / 60;
  d.vsyncMs = vsyncs(0, 1000, iv);
  d.events.push_back(ev(0, tr::KSample, "box", {{"translateX", 0}}));
  for (int i = 1; i <= 10; i++) {
    d.events.push_back(ev(200 + i * iv, tr::KStyle, "box", {{"translateX", i * 10.0}}));
    d.events.push_back(ev(200 + i * iv, tr::KLog, "p", {{"value", i * 10.0}}));
  }
  Json a = tr::analyze(d);
  const Json &style = findSeries(a, "style:box.translateX")->get("segments")->a.at(0);
  CHECK_EQ(style.get("from")->n, 0);  // from the rendered view, not the first worklet value (10)
  CHECK_EQ(style.get("fromSource")->s, "view");
  const Json &log = findSeries(a, "log:p")->get("segments")->a.at(0);
  CHECK_EQ(log.get("from")->n, 10);
  CHECK(log.get("startedBeforeFirstSample") && log.get("startedBeforeFirstSample")->b);
}

TEST(trace_analysis_transform_compose_and_order) {
  tr::Decoded d;
  tr::Event e = ev(0, tr::KStyle, "a", {{"transform.0.translateX", 10}});
  e.fields.emplace_back("transform.1.rotate", str("90deg"));
  d.events.push_back(e);
  tr::Event f = ev(0, tr::KStyle, "b", {});
  f.fields.emplace_back("transform.0.rotate", str("90deg"));
  tr::Value ten;
  ten.type = tr::FNum;
  ten.num = 10;
  f.fields.emplace_back("transform.1.translateX", ten);
  d.events.push_back(f);
  Json a = tr::analyze(d);
  CHECK(std::fabs(findSeries(a, "style:a.translateX")->get("last")->n - 10) < 1e-6);
  CHECK(std::fabs(findSeries(a, "style:a.rotate")->get("last")->n - 90) < 1e-6);
  // Rotate first: the translation runs along the rotated x axis, i.e. down.
  CHECK(std::fabs(findSeries(a, "style:b.translateX")->get("last")->n) < 1e-6);
  CHECK(std::fabs(findSeries(a, "style:b.translateY")->get("last")->n - 10) < 1e-6);
  bool orderOnB = false;
  for (auto &x : a.get("findings")->a) if (x.get("kind")->s == "transform-order") orderOnB = x.get("target")->s == "b";
  CHECK(orderOnB);
}

TEST(trace_analysis_interpolations) {
  tr::Decoded d;
  auto call = [&](double t, const std::string &label, double x, std::vector<double> in, std::vector<tr::Value> out, tr::Value y,
                  const std::string &ext, bool color = false) {
    tr::Event e = ev(t, tr::KInterp, label, {{"x", x}});
    for (size_t i = 0; i < in.size(); i++) {
      tr::Value v;
      v.type = tr::FNum;
      v.num = in[i];
      e.fields.emplace_back("in." + std::to_string(i), v);
    }
    for (size_t i = 0; i < out.size(); i++) e.fields.emplace_back("out." + std::to_string(i), out[i]);
    e.fields.emplace_back("y", y);
    e.fields.emplace_back("extrapolateLeft", str(ext));
    e.fields.emplace_back("extrapolateRight", str(ext));
    tr::Value c;
    c.type = tr::FBool;
    c.num = color ? 1 : 0;
    e.fields.emplace_back("color", c);
    d.events.push_back(e);
  };
  auto num = [](double v) { tr::Value x; x.type = tr::FNum; x.num = v; return x; };
  // Extend past the range: output 1.5 for an opacity range [0, 1].
  call(0, "fade", 0.5, {0, 1}, {num(0), num(1)}, num(0.5), "extend");
  call(16, "fade", 1.5, {0, 1}, {num(0), num(1)}, num(1.5), "extend");
  // Clamp pinned for 200 ms.
  for (int i = 0; i <= 12; i++) call(i * 16.7, "slide", 2 + i, {0, 1}, {num(0), num(100)}, num(100), "clamp");
  // Unsorted input range.
  call(0, "bad", 0.5, {1, 0}, {num(0), num(1)}, num(0.5), "extend");
  // Red -> cyan in RGB passes through gray.
  call(0, "tint", 0.5, {0, 1}, {str("#FF0000"), str("#00FFFF")}, str("rgba(128, 128, 128, 1)"), "clamp", true);
  Json a = tr::analyze(d);
  CHECK(hasFinding(a, "extrapolated"));
  CHECK(hasFinding(a, "clamped"));
  CHECK(hasFinding(a, "input-range-not-increasing"));
  CHECK(hasFinding(a, "gray-midpoint"));
  for (auto &i : a.get("interpolations")->a) {
    if (i.get("label")->s == "fade") CHECK(std::fabs(i.get("extrapolated")->get("maxBeyondOutput")->n - 0.5) < 1e-9);
    if (i.get("label")->s == "slide") CHECK(i.get("clamped")->get("longestPinnedMs")->n > 190);
  }
}

TEST(trace_vsync_feeds_running_recordings) {
  tr::reset();
  tr::start("v", Json::object());
  CHECK(UiTreeQueryFpsNeedsFrames() == 1);
  double base = double(tr::nowNs()) / 1e9;
  for (int i = 0; i < 20; i++) UiTreeQueryFpsFrame(base + i / 60.0, 1e12 + i * 16.7);
  Json d = traceCmd(R"J({"action":"dump","tag":"v"})J");
  CHECK_EQ(d.get("frames")->get("count")->n, 20);
  CHECK_EQ(d.get("refreshHz")->n, 60);
  tr::reset();
  UiTreeQueryFpsReset();
}


// ---- motion simulator: animations with a known answer -----------------------------------------------
// Renders a program of motions the way the app would report it (one value per frame, entries only when
// the value changed, optional pixel rounding / integer rounding / angle wrapping / dropped frames) and
// lets tests check that the analysis recovers every motion: count, from, to, duration and curve.

namespace sim {

double bezier(double x1, double y1, double x2, double y2, double x) {
  // CSS cubic-bezier: solve x(t) = x by bisection, return y(t).
  double lo = 0, hi = 1, t = x;
  for (int i = 0; i < 60; i++) {
    t = (lo + hi) / 2;
    double cx = 3 * (1 - t) * (1 - t) * t * x1 + 3 * (1 - t) * t * t * x2 + t * t * t;
    if (cx < x) lo = t; else hi = t;
  }
  return 3 * (1 - t) * (1 - t) * t * y1 + 3 * (1 - t) * t * t * y2 + t * t * t;
}

struct Curve {
  std::string family;  // what the analysis must report
  std::function<double(double)> f;
};

Curve linear() { return {"linear", [](double u) { return u; }}; }
Curve cssEase() { return {"ease", [](double u) { return bezier(0.25, 0.1, 0.25, 1, u); }}; }
Curve cssEaseIn() { return {"ease-in", [](double u) { return bezier(0.42, 0, 1, 1, u); }}; }
Curve cssEaseOut() { return {"ease-out", [](double u) { return bezier(0, 0, 0.58, 1, u); }}; }
Curve cssEaseInOut() { return {"ease-in-out", [](double u) { return bezier(0.42, 0, 0.58, 1, u); }}; }
Curve quadOut() { return {"ease-out", [](double u) { return 1 - (1 - u) * (1 - u); }}; }
Curve quadIn() { return {"ease-in", [](double u) { return u * u; }}; }
Curve quadInOut() { return {"ease-in-out", [](double u) { return u < 0.5 ? 2 * u * u : 1 - 2 * (1 - u) * (1 - u); }}; }
Curve cubicOut() { return {"ease-out", [](double u) { return 1 - std::pow(1 - u, 3); }}; }
Curve cubicInOut() { return {"ease-in-out", [](double u) { return u < 0.5 ? 4 * u * u * u : 1 - std::pow(-2 * u + 2, 3) / 2; }}; }
// Underdamped spring 0 -> 1 over the motion's duration (it settles near u = 1).
Curve spring(double zeta) {
  return {"spring", [zeta](double u) {
            double w = 4.6 / zeta / 1.0;  // settles (5 % envelope) by u = 1
            double wd = w * std::sqrt(1 - zeta * zeta);
            return 1 - std::exp(-zeta * w * u) * (std::cos(wd * u) + zeta / std::sqrt(1 - zeta * zeta) * std::sin(wd * u));
          }};
}

struct Motion {
  double start, duration, from, to;
  Curve curve;
};

struct Options {
  double hz = 60;
  double pixel = 0;            // round values to this step (rendered views); 0 = exact
  bool integers = false;       // round to whole numbers (a logged count)
  bool wrapAngles = false;     // report angles in (-180, 180] like a decomposed matrix
  std::vector<int> drop;       // vsync indices that never arrive
  double end = -1;             // recording length; default: last motion + 400 ms
  uint8_t kind = tr::KStyle;   // KStyle: entries only while values change; KSample: also the first frame
  std::string name = "box", prop = "translateY";
};

tr::Decoded run(const std::vector<Motion> &motions, const Options &o) {
  tr::Decoded d;
  d.refreshHz = o.hz;
  double iv = 1000.0 / o.hz;
  double end = o.end;
  if (end < 0) for (auto &m : motions) end = std::max(end, m.start + m.duration + 400);
  d.durationMs = end;
  bool first = true;
  double last = NAN;
  int frame = 0;
  for (frame = 0; frame * iv <= end + 1e-9; frame++) {
    double t = frame * iv;  // no accumulated float error: frame k is exactly k intervals in
    if (std::find(o.drop.begin(), o.drop.end(), frame) != o.drop.end()) continue;
    d.vsyncMs.push_back(t);
    // The value at t: the latest motion that has started, else the first motion's start value.
    double v = motions.empty() ? 0 : motions.front().from;
    for (auto &m : motions) {
      if (t + 1e-6 < m.start) break;
      double u = std::clamp((t - m.start) / m.duration + 1e-9, 0.0, 1.0);
      v = m.from + (m.to - m.from) * m.curve.f(u);
    }
    if (o.integers) v = std::round(v);
    if (o.pixel > 0) v = std::round(v / o.pixel) * o.pixel;
    if (o.wrapAngles) v = std::remainder(v, 360.0);
    bool changed = std::isnan(last) || std::fabs(v - last) > 1e-9;
    // Style updaters run once at mount and the sampler records a view's first frame: both report the
    // initial value; afterwards only changes are reported.
    if (changed || first) {
      tr::Event e;
      e.t = t;
      e.kind = o.kind;
      e.name = o.name;
      e.thread = tr::TMain;
      tr::Value val;
      val.type = tr::FNum;
      val.num = v;
      e.fields.emplace_back(o.prop, val);
      d.events.push_back(e);
    }
    first = false;
    last = v;
  }
  return d;
}

const Json *series(const Json &a, const std::string &name) {
  for (auto &s : a.get("series")->a) if (s.get("name")->s == name) return &s;
  return nullptr;
}

// How long a motion visibly moves on a pixel grid: its tail closer than half a pixel to the end
// changes nothing on screen.
double visibleDuration(const Motion &m, double pixel) {
  if (pixel <= 0) return m.duration;
  auto at = [&](double u) { return m.from + (m.to - m.from) * m.curve.f(u); };
  double end = 1, begin = 0;
  for (int i = 1000; i >= 0; i--) {
    if (std::fabs(m.to - at(i / 1000.0)) >= pixel / 2) { end = std::min(1.0, i / 1000.0 + 0.001); break; }
  }
  for (int i = 0; i <= 1000; i++) {
    if (std::fabs(at(i / 1000.0) - m.from) >= pixel / 2) { begin = std::max(0.0, i / 1000.0 - 0.001); break; }
  }
  return m.duration * std::max(0.0, end - begin);
}

// Checks one recovered segment against its motion: from, to, duration within `frames` frames.
std::string mismatch(const Json &seg, const Motion &m, double hz, double valueTol, double frames = 2.5, double pixel = 0) {
  char buf[256];
  double iv = 1000.0 / hz;
  double from = seg.get("from")->n, to = seg.get("to")->n, dur = seg.get("durationMs")->n;
  double expected = visibleDuration(m, pixel);
  if (std::fabs(from - m.from) > valueTol || std::fabs(to - m.to) > valueTol || std::fabs(dur - expected) > frames * iv) {
    std::snprintf(buf, sizeof buf, "segment %g -> %g in %gms, expected %g -> %g in %gms", from, to, dur, m.from, m.to, expected);
    return buf;
  }
  return "";
}

} // namespace sim

TEST(motion_curves_are_classified_by_fit) {
  // Every standard easing, 300 ms, 0 -> 200, at 60 and 120 Hz: one segment, right family.
  for (double hz : {60.0, 120.0}) {
    for (auto c : {sim::linear(), sim::cssEase(), sim::cssEaseIn(), sim::cssEaseOut(), sim::cssEaseInOut(), sim::quadIn(), sim::quadOut(),
                   sim::quadInOut(), sim::cubicOut(), sim::cubicInOut()}) {
      sim::Motion m{100, 300, 0, 200, c};
      sim::Options o;
      o.hz = hz;
      Json a = tr::analyze(sim::run({m}, o));
      const Json &segs = *sim::series(a, "style:box.translateY")->get("segments");
      CHECK_EQ(segs.a.size(), size_t(1));
      if (segs.a.empty()) continue;
      std::string got = segs.a[0].get("curve")->s;
      if (got != c.family) std::fprintf(stderr, "  %g Hz: expected %s, got %s\n", hz, c.family.c_str(), got.c_str());
      CHECK_EQ(got, c.family);
      std::string mm = sim::mismatch(segs.a[0], m, hz, 0.5);
      if (!mm.empty()) std::fprintf(stderr, "  %s\n", mm.c_str());
      CHECK(mm.empty());
    }
  }
}

TEST(motion_springs_keep_their_oscillation_in_one_segment) {
  for (double zeta : {0.3, 0.5, 0.7}) {
    sim::Motion m{100, 600, 600, 0, sim::spring(zeta)};
    Json a = tr::analyze(sim::run({m}, {}));
    const Json &segs = *sim::series(a, "style:box.translateY")->get("segments");
    if (segs.a.size() != 1) {
      std::fprintf(stderr, "  zeta %g: %zu segments:", zeta, segs.a.size());
      for (auto &x : segs.a) std::fprintf(stderr, " [%g-%g %g->%g]", x.get("start")->n, x.get("end")->n, x.get("from")->n, x.get("to")->n);
      std::fprintf(stderr, "\n");
    }
    CHECK_EQ(segs.a.size(), size_t(1));
    if (segs.a.empty()) continue;
    CHECK(segs.a[0].get("curve")->s.rfind("spring", 0) == 0);
    CHECK(segs.a[0].get("overshoot")->n > 0.01);
    CHECK(std::fabs(segs.a[0].get("to")->n) < 12);  // within 2 % of the 600 pt move (the spring's envelope at u = 1)
  }
  // The same spring rendered on a 1/3 pt pixel grid: its slow sub-pixel tail must not split it off.
  sim::Options px;
  px.kind = tr::KSample;
  px.pixel = 1.0 / 3;
  Json a = tr::analyze(sim::run({{100, 600, 600, 0, sim::spring(0.5)}}, px));
  CHECK_EQ(sim::series(a, "view:box.translateY")->get("segments")->a.size(), size_t(1));
}

TEST(motion_back_to_back_and_round_trips_split) {
  // Month switch: out 0 -> -24 (120 ms), a 35 ms hold, then in from +24 -> 0 (180 ms): two segments.
  std::vector<sim::Motion> ms = {{100, 116.67, 0, -24, sim::quadIn()}, {250, 183.33, 24, 0, sim::quadOut()}};
  Json a = tr::analyze(sim::run(ms, {}));
  const Json &segs = *sim::series(a, "style:box.translateY")->get("segments");
  if (segs.a.size() != 2) for (auto &x : segs.a) std::fprintf(stderr, "  switch [%g-%g %g->%g]\n", x.get("start")->n, x.get("end")->n, x.get("from")->n, x.get("to")->n);
  CHECK_EQ(segs.a.size(), size_t(2));
  if (segs.a.size() == 2) {
    CHECK(sim::mismatch(segs.a[0], ms[0], 60, 0.5).empty());
    std::string mm = sim::mismatch(segs.a[1], ms[1], 60, 0.5);
    if (!mm.empty()) {
      std::fprintf(stderr, "  switch in: %s\n", mm.c_str());
      for (auto &x : segs.a) std::fprintf(stderr, "    [%g-%g %g->%g]\n", x.get("start")->n, x.get("end")->n, x.get("from")->n, x.get("to")->n);
      tr::Decoded dd = sim::run(ms, {});
      for (auto &e : dd.events) if (e.t > 180 && e.t < 300) std::fprintf(stderr, "    t=%g v=%g\n", e.t, e.fields[0].second.num);
    }
    CHECK(mm.empty());
  }
  // A ring that is sent to 88 and, half way, back to 61.72: two segments, the second reverses.
  std::vector<sim::Motion> rt = {{100, 600, 61.72, 88.36, sim::quadInOut()}, {400, 600, 75.04, 61.72, sim::quadInOut()}};
  Json b = tr::analyze(sim::run(rt, {}));
  const Json &segs2 = *sim::series(b, "style:box.translateY")->get("segments");
  if (segs2.a.size() != 2) for (auto &x : segs2.a) std::fprintf(stderr, "  ring [%g-%g %g->%g]\n", x.get("start")->n, x.get("end")->n, x.get("from")->n, x.get("to")->n);
  CHECK_EQ(segs2.a.size(), size_t(2));
  for (auto &s : segs2.a) CHECK(s.get("anticipation") == nullptr || s.get("anticipation")->n < 0.5);
  // Two eased animations with an 80 ms planned pause between them: two segments, no stall.
  std::vector<sim::Motion> pause = {{100, 300, 0, 100, sim::cubicOut()}, {480, 300, 100, 200, sim::cubicInOut()}};
  Json c = tr::analyze(sim::run(pause, {}));
  CHECK_EQ(sim::series(c, "style:box.translateY")->get("segments")->a.size(), size_t(2));
  CHECK(!hasFinding(c, "stall"));
}

TEST(motion_slow_integer_tail_stays_in_its_segment) {
  // A percent count-up with an eased tail: the last step arrives 100+ ms after the previous one.
  sim::Options o;
  o.integers = true;
  o.prop = "percent";
  sim::Motion m{100, 900, 0, 62, sim::cubicOut()};
  Json a = tr::analyze(sim::run({m}, o));
  const Json &segs = *sim::series(a, "style:box.percent")->get("segments");
  CHECK_EQ(segs.a.size(), size_t(1));
  if (!segs.a.empty()) CHECK_EQ(segs.a[0].get("to")->n, 62);
}

TEST(motion_rotation_unwraps) {
  sim::Options o;
  o.kind = tr::KSample;
  o.prop = "rotate";
  o.wrapAngles = true;
  // 0 -> 270 crosses 180, where a decomposed angle wraps to -180.
  sim::Motion m{100, 280, 0, 270, sim::quadInOut()};
  Json a = tr::analyze(sim::run({m}, o));
  const Json &segs = *sim::series(a, "view:box.rotate")->get("segments");
  CHECK_EQ(segs.a.size(), size_t(1));
  if (!segs.a.empty()) CHECK(std::fabs(segs.a[0].get("to")->n - 270) < 0.01);
}

TEST(motion_stalls_only_for_real_hitches) {
  // A slow bar on a 1/3 pt grid updates every few frames: not a stall.
  sim::Options px;
  px.kind = tr::KSample;
  px.pixel = 1.0 / 3;
  px.prop = "width";
  Json slow = tr::analyze(sim::run({{100, 400, 266, 255.33, sim::quadInOut()}}, px));
  CHECK(!hasFinding(slow, "stall"));
  // Dropped frames mid-animation: reported as dropped, once.
  sim::Options drop;
  drop.drop = {15, 16, 17, 18};
  Json d = tr::analyze(sim::run({{100, 400, 0, 300, sim::linear()}}, drop));
  CHECK(hasFinding(d, "dropped-frames"));
  int n = 0;
  for (auto &f : d.get("findings")->a) n += f.get("kind")->s == "dropped-frames";
  CHECK_EQ(n, 1);
}

TEST(motion_stalls_and_hitches_from_ground_truth) {
  // A worklet that skips 4 frames mid-animation (frames keep coming) and then catches up: a stall.
  sim::Options o;
  tr::Decoded d = sim::run({{100, 400, 0, 300, sim::linear()}}, o);
  std::vector<tr::Event> kept;
  for (auto &e : d.events) if (!(e.t > 250 && e.t < 320)) kept.push_back(e);
  d.events = kept;
  Json a = tr::analyze(d);
  if (!hasFinding(a, "stall")) std::fprintf(stderr, "  findings: %s\n  segments: %s\n", a.get("findings")->dump().c_str(), sim::series(a, "style:box.translateY")->get("segments")->dump().c_str());
  CHECK(hasFinding(a, "stall"));
  // Staggered bars (row N starts N x 60 ms later), each its own series: no stall, no drops.
  tr::Decoded st;
  for (int n = 0; n < 4; n++) {
    sim::Options so;
    so.name = "bar-" + std::to_string(n);
    so.prop = "width";
    tr::Decoded one = sim::run({{100 + n * 60.0, 500, 0, 180, sim::cubicOut()}}, so);
    if (n == 0) st = one;
    else st.events.insert(st.events.end(), one.events.begin(), one.events.end());
  }
  std::stable_sort(st.events.begin(), st.events.end(), [](const tr::Event &x, const tr::Event &y) { return x.t < y.t; });
  Json b = tr::analyze(st);
  CHECK(!hasFinding(b, "stall"));
  CHECK(!hasFinding(b, "dropped-frames"));
  // One hitch seen by three values of one view: reported once.
  tr::Decoded h;
  for (const char *prop : {"x", "y", "originY"}) {
    sim::Options ho;
    ho.kind = tr::KSample;
    ho.prop = prop;
    ho.drop = {18, 19, 20};
    tr::Decoded one = sim::run({{100, 400, 0, 200, sim::linear()}}, ho);
    if (h.events.empty()) h = one;
    else h.events.insert(h.events.end(), one.events.begin(), one.events.end());
  }
  std::stable_sort(h.events.begin(), h.events.end(), [](const tr::Event &x, const tr::Event &y) { return x.t < y.t; });
  Json c = tr::analyze(h);
  int drops = 0;
  for (auto &f : c.get("findings")->a) drops += f.get("kind")->s == "dropped-frames";
  CHECK_EQ(drops, 1);
}

TEST(motion_declared_vs_rendered_lag_and_applied) {
  // The screen follows the worklet two frames late; the worklet also logs one extra early step that
  // never renders (a value set before layout). Lag must read ~2 frames, not the stray step.
  sim::Options dec;
  dec.name = "sheet";
  sim::Options ren = dec;
  ren.kind = tr::KSample;
  double iv = 1000.0 / 60;
  tr::Decoded d = sim::run({{100, 450, 392, 0, sim::cubicOut()}}, dec);
  tr::Decoded r = sim::run({{100 + 2 * iv, 450, 392, 0, sim::cubicOut()}}, ren);
  tr::Event stray = d.events.front();
  stray.t = 40;
  stray.fields[0].second.num = 844;
  d.events.insert(d.events.begin() + 1, stray);
  d.events.insert(d.events.end(), r.events.begin(), r.events.end());
  std::stable_sort(d.events.begin(), d.events.end(), [](const tr::Event &x, const tr::Event &y) { return x.t < y.t; });
  d.watched = {"sheet"};
  Json a = tr::analyze(d);
  const Json *j = nullptr;
  for (auto &x : a.get("joins")->a) if (x.get("target")->s == "sheet") j = &x;
  CHECK(j != nullptr);
  if (j) {
    double lag = j->get("lag")->a.at(0).get("lagFrames")->n;
    if (!(lag > 1.5 && lag < 2.5)) std::fprintf(stderr, "  lag %g frames\n", lag);
    CHECK(lag > 1.5 && lag < 2.5);
    CHECK(j->get("applied")->b);
  }
  CHECK(!hasFinding(a, "render-lag"));
  // Stopped mid-motion: declared still moving at the end, rendered behind it: not "not-applied".
  tr::Decoded m = sim::run({{100, 450, 392, 0, sim::cubicOut()}}, dec);
  tr::Decoded mr = sim::run({{100 + 2 * iv, 450, 392, 0, sim::cubicOut()}}, ren);
  m.events.insert(m.events.end(), mr.events.begin(), mr.events.end());
  std::stable_sort(m.events.begin(), m.events.end(), [](const tr::Event &x, const tr::Event &y) { return x.t < y.t; });
  m.events.erase(std::remove_if(m.events.begin(), m.events.end(), [](const tr::Event &e) { return e.t > 300; }), m.events.end());
  m.durationMs = 300;
  m.watched = {"sheet"};
  CHECK(!hasFinding(tr::analyze(m), "not-applied"));
  // The view unmounts before the declared value finishes: not "not-applied" either.
  tr::Decoded u = sim::run({{100, 450, 392, 0, sim::cubicOut()}}, dec);
  tr::Decoded ur = sim::run({{100 + 2 * iv, 450, 392, 0, sim::cubicOut()}}, ren);
  ur.events.erase(std::remove_if(ur.events.begin(), ur.events.end(), [](const tr::Event &e) { return e.t > 250; }), ur.events.end());
  tr::Event gone;
  gone.t = 260;
  gone.kind = tr::KNative;
  gone.name = "sheet";
  tr::Value ev;
  ev.type = tr::FStr;
  ev.str = "unmounted";
  gone.fields.emplace_back("event", ev);
  u.events.insert(u.events.end(), ur.events.begin(), ur.events.end());
  u.events.push_back(gone);
  std::stable_sort(u.events.begin(), u.events.end(), [](const tr::Event &x, const tr::Event &y) { return x.t < y.t; });
  u.watched = {"sheet"};
  CHECK(!hasFinding(tr::analyze(u), "not-applied"));
  CHECK(hasFinding(tr::analyze(u), "removed-while-moving"));  // its exit was not all drawn by it
  // Found only mid-motion (a view resolved late, a screen mounted mid-transition): said so.
  tr::Decoded late = sim::run({{100, 450, 392, 0, sim::cubicOut()}}, ren);
  late.events.erase(std::remove_if(late.events.begin(), late.events.end(), [](const tr::Event &e) { return e.t < 150; }), late.events.end());
  late.watched = {"sheet"};
  CHECK(hasFinding(tr::analyze(late), "first-seen-moving"));
  CHECK(!hasFinding(tr::analyze(u), "first-seen-moving"));
  // Mounted right where its motion starts (a pushed screen at 390 on its first frame): seen from the start.
  tr::Event born;
  born.t = late.events.empty() ? 150 : late.events.front().t - iv;
  born.kind = tr::KNative;
  born.name = "sheet";
  tr::Value bv;
  bv.type = tr::FStr;
  bv.str = "mounted";
  born.fields.emplace_back("event", bv);
  late.events.insert(late.events.begin(), born);
  CHECK(!hasFinding(tr::analyze(late), "first-seen-moving"));
  // A real shortfall: the screen stops at 40 while the worklet settles at 0.
  tr::Decoded f = sim::run({{100, 450, 392, 0, sim::cubicOut()}}, dec);
  tr::Decoded fr = sim::run({{100 + 2 * iv, 450, 392, 40, sim::cubicOut()}}, ren);
  f.events.insert(f.events.end(), fr.events.begin(), fr.events.end());
  std::stable_sort(f.events.begin(), f.events.end(), [](const tr::Event &x, const tr::Event &y) { return x.t < y.t; });
  f.watched = {"sheet"};
  CHECK(hasFinding(tr::analyze(f), "not-applied"));
}

TEST(motion_unchanged_declared_value_is_judged_even_at_the_end) {
  // A worklet returns opacity 1 on every frame up to the end of the recording; it never moved, so
  // "applied" is judged (true), not left as "still moving".
  tr::Decoded d;
  d.durationMs = 400;
  d.refreshHz = 60;
  d.watched = {"sheet"};
  for (int i = 0; i < 24; i++) {
    tr::Event e;
    e.t = 2 + i * 1000.0 / 60;
    e.kind = tr::KStyle;
    e.name = "sheet";
    tr::Value v;
    v.type = tr::FNum;
    v.num = 1;
    e.fields.emplace_back("opacity", v);
    d.events.push_back(e);
  }
  tr::Event s;
  s.t = 1;
  s.kind = tr::KSample;
  s.name = "sheet";
  tr::Value v;
  v.type = tr::FNum;
  v.num = 1;
  s.fields.emplace_back("opacity", v);
  d.events.insert(d.events.begin(), s);
  Json a = tr::analyze(d);
  const Json *j = nullptr;
  for (auto &x : a.get("joins")->a) if (x.get("prop")->s == "opacity") j = &x;
  CHECK(j && j->get("applied")->t == Json::T::Bool && j->get("applied")->b);
}

TEST(motion_instant_steps_far_apart_are_separate) {
  // Reduced motion: a bar's width jumps without animating, seconds apart, logged only on change
  // (and, the second time, logged again unchanged on every frame for a while).
  for (int repeated = 0; repeated < 2; repeated++) {
    tr::Decoded d;
    d.durationMs = 15000;
    d.refreshHz = 60;
    std::vector<std::pair<double, double>> steps = {{100, 0}, {600, 100}, {4200, 96}, {9000, 97.43}, {14600, 96}};
    for (auto [t, v] : steps) {
      int copies = repeated ? 30 : 1;
      for (int k = 0; k < copies; k++) {
        tr::Event e;
        e.t = t + k * 1000.0 / 60;
        e.kind = tr::KStyle;
        e.name = "fill";
        tr::Value x;
        x.type = tr::FNum;
        x.num = v;
        e.fields.emplace_back("width", x);
        d.events.push_back(e);
      }
    }
    Json a = tr::analyze(d);
    const Json &segs = *sim::series(a, "style:fill.width")->get("segments");
    if (segs.a.size() != 4) std::fprintf(stderr, "  repeated=%d: %s\n", repeated, segs.dump().c_str());
    CHECK_EQ(segs.a.size(), size_t(4));
    for (auto &sg : segs.a) {
      CHECK(sg.get("durationMs")->n <= 20);
      CHECK(sg.get("overshoot")->n == 0);
    }
  }
}

TEST(motion_long_frame_drop_near_the_end_stays_one_motion) {
  // The device stops delivering frames for ~130 ms while an animation runs; when frames come back
  // the motion has finished, so the catch-up lands on its end value. Still one motion.
  for (int startDrop : {6, 8, 10}) {
    sim::Options o;
    o.kind = tr::KSample;
    o.name = "anim-native";
    o.prop = "translateX";
    for (int k = startDrop; k < startDrop + 8; k++) o.drop.push_back(k);
    Json a = tr::analyze(sim::run({{100, 300, 0, 120, sim::quadInOut()}}, o));
    const Json &segs = *sim::series(a, "view:anim-native.translateX")->get("segments");
    if (segs.a.size() != 1) std::fprintf(stderr, "  drop from %d: %s\n", startDrop, segs.dump().c_str());
    CHECK_EQ(segs.a.size(), size_t(1));
  }
}

TEST(motion_held_frame_then_catch_up_stays_one_motion) {
  // Recorded on an Android emulator: a spring whose rendered view held one frame at its first value
  // (the unchanged frame is not stored), then caught up over two frames.
  std::vector<std::pair<double, double>> pts = {{32.06, 0}, {332.01, 1.015}, {366.3, 42.902}, {380.81, 72.103}, {396.93, 98.397},
                                                {415.65, 118.628}, {431.1, 131.754}, {451.39, 138.245}, {464.43, 139.466}, {479.83, 137.129},
                                                {498.67, 132.896}, {512.78, 128.132}, {533.12, 123.791}, {550, 120.5}, {566.7, 118.9},
                                                {583.3, 118.6}, {600, 119.1}, {616.7, 119.7}, {633.3, 120.1}, {650, 120.2}, {666.7, 120.1}, {683.3, 120}};
  tr::Decoded d;
  d.refreshHz = 60;
  d.durationMs = 1200;
  for (double t = 0; t <= 1200; t += 1000.0 / 60) d.vsyncMs.push_back(t + 15.3);
  for (auto [t, v] : pts) {
    tr::Event e;
    e.t = t;
    e.kind = tr::KSample;
    e.name = "anim-box";
    tr::Value x;
    x.type = tr::FNum;
    x.num = v;
    e.fields.emplace_back("translateX", x);
    d.events.push_back(e);
  }
  Json a = tr::analyze(d);
  const Json &segs = *sim::series(a, "view:anim-box.translateX")->get("segments");
  if (segs.a.size() != 1) std::fprintf(stderr, "  %s\n", segs.dump().c_str());
  CHECK_EQ(segs.a.size(), size_t(1));
}

TEST(motion_values_with_units_are_numbers) {
  tr::Decoded d;
  d.durationMs = 1000;
  d.refreshHz = 60;
  for (int i = 0; i <= 10; i++) {
    tr::Event e;
    e.t = 100 + i * 1000.0 / 60;
    e.kind = tr::KStyle;
    e.name = "bar";
    tr::Value w, r;
    w.type = tr::FStr;
    w.str = std::to_string(i * 6.8) + "%";
    r.type = tr::FStr;
    r.str = std::to_string(i * 18) + "deg";
    e.fields.emplace_back("width", w);
    e.fields.emplace_back("rotate", r);
    d.events.push_back(e);
  }
  Json a = tr::analyze(d);
  const Json *w = sim::series(a, "style:bar.width");
  const Json *r = sim::series(a, "style:bar.rotate");
  CHECK(w && std::fabs(w->get("last")->n - 68) < 0.01);
  CHECK(r && std::fabs(r->get("last")->n - 180) < 0.01);
}

TEST(motion_recycled_view_starts_fresh_at_mount) {
  // The old view sat at translateY 0; a recycled view mounts at 200 and animates 392 -> 0. The
  // mount boundary keeps the old value out: one segment 392 -> 0, not a jump from 0.
  sim::Options o;
  o.kind = tr::KSample;
  o.name = "sheet";
  tr::Decoded d = sim::run({{220, 400, 392, 0, sim::cubicOut()}}, o);
  // Before the mount: the old view's value 0 at t = 100 (the simulator's first frame shows 392).
  d.events.erase(d.events.begin());
  tr::Event old = d.events.front();
  old.t = 100;
  old.fields[0].second.num = 0;
  d.events.insert(d.events.begin(), old);
  tr::Event mount;
  mount.t = 200;
  mount.kind = tr::KNative;
  mount.name = "sheet";
  tr::Value ev;
  ev.type = tr::FStr;
  ev.str = "mounted";
  mount.fields.emplace_back("event", ev);
  d.events.push_back(mount);
  tr::Event first = d.events[1];
  first.t = 216.67;
  first.fields[0].second.num = 392;
  d.events.push_back(first);
  std::stable_sort(d.events.begin(), d.events.end(), [](const tr::Event &x, const tr::Event &y) { return x.t < y.t; });
  Json a = tr::analyze(d);
  const Json &segs = *sim::series(a, "view:sheet.translateY")->get("segments");
  CHECK_EQ(segs.a.size(), size_t(1));
  if (!segs.a.empty()) {
    CHECK_EQ(segs.a[0].get("from")->n, 392);
    CHECK(segs.a[0].get("overshoot")->n < 0.01);
  }
}

TEST(trace_lifetime_events_reset_the_sampler) {
  tr::reset();
  traceCmd(R"J({"action":"start","tag":"life","watch":{"ids":["card"],"props":["shadow"]}})J");
  unsigned props = 0;
  int idx = UiTreeQueryTraceResolve("card", &props);
  CHECK_EQ(props, unsigned(tr::PShadow));
  double v[tr::SCount];
  for (double &x : v) x = std::nan("");
  v[tr::SShadowOpacity] = 0.12;
  v[tr::SShadowRadius] = 12;
  UiTreeQueryTraceSample(idx, v);
  UiTreeQueryTraceSample(idx, v);  // unchanged: skipped
  UiTreeQueryTraceMounted(idx);    // a recycled view: the same values are stored again
  UiTreeQueryTraceSample(idx, v);
  UiTreeQueryTraceUnmounted(idx);
  Json d = traceCmd(R"J({"action":"dump","tag":"life","raw":true})J");
  int samples = 0, mounted = 0, unmounted = 0;
  for (auto &e : d.get("events")->a) {
    if (e.get("kind")->s == "view") samples++;
    if (e.get("kind")->s == "native" && e.get("data")->get("event")->s == "mounted") mounted++;
    if (e.get("kind")->s == "native" && e.get("data")->get("event")->s == "left-window") unmounted++;
  }
  CHECK_EQ(samples, 2);
  CHECK_EQ(mounted, 1);
  CHECK_EQ(unmounted, 1);
  CHECK(sim::series(d, "view:card.shadowRadius") != nullptr);
  tr::reset();
}

TEST(trace_watch_patterns_are_not_repeated_and_drops_have_times) {
  tr::reset();
  traceCmd(R"J({"action":"start","tag":"dup","max":5000,"watch":{"ids":["row*","sheet"],"props":["frame"]}})J");
  int h = tr::find("dup", 3);
  tr::watch(h, {"row*", "sheet"}, tr::POpacity);  // a screen re-rendering its trace.watch call
  tr::watch(h, {"row*"}, tr::POpacity);
  Json l = traceCmd(R"J({"action":"list"})J");
  const Json &rec = l.get("recordings")->a.at(0);
  CHECK_EQ(rec.get("watch")->a.size(), size_t(2));
  CHECK_EQ(rec.get("maxMs")->n, 5000);
  unsigned props = 0;
  UiTreeQueryTraceResolve("row-1", &props);
  CHECK_EQ(props, unsigned(tr::PFrame | tr::POpacity));
  tr::reset();
  // Drop times: frames at 60 Hz with a 50 ms hole after 100 ms.
  tr::Decoded d;
  d.refreshHz = 60;
  d.durationMs = 300;
  for (double t = 0; t <= 300; t += 1000.0 / 60) if (!(t > 101 && t < 150)) d.vsyncMs.push_back(t);
  Json a = tr::analyze(d);
  const Json *drops = a.get("frames")->get("drops");
  CHECK(drops && drops->a.size() == 1);
  if (drops && !drops->a.empty()) {
    CHECK(std::fabs(drops->a[0].get("at")->n - 100) < 0.5);
    CHECK_EQ(drops->a[0].get("frames")->n, 2);
  }
}

namespace gs = uitq::gesture;

gs::Player player(const std::string &json) {
  gs::Plan p;
  std::string err;
  bool ok = gs::parse(Json::parse(json), p, err);
  if (!ok) std::fprintf(stderr, "  parse: %s\n", err.c_str());
  return gs::Player(std::move(p));
}

std::string kinds(const std::vector<gs::Action> &as) {
  static const char *n[] = {"down", "move", "up", "cancel"};
  std::string o;
  for (auto &a : as) o += std::string(n[a.type]) + (a.pointer ? std::to_string(a.pointer) : "") + " ";
  return o;
}

// kinds() with each run of 120 Hz samples counted once.
std::string runs(const std::vector<gs::Action> &as) {
  std::string o, k = kinds(as), last;
  size_t i = 0;
  while (i < k.size()) {
    size_t j = k.find(' ', i);
    std::string w = k.substr(i, j - i);
    if (!(w == "move" && last == "move")) o += w + " ";
    last = w;
    i = j + 1;
  }
  return o;
}

// The actions without the samples before the last move (the state at the end of the step).
std::vector<gs::Action> tail(std::vector<gs::Action> as) {
  std::vector<gs::Action> o;
  for (size_t i = 0; i < as.size(); i++) {
    if (as[i].type == gs::Action::Move && i + 1 < as.size() && as[i + 1].type == gs::Action::Move) continue;
    o.push_back(as[i]);
  }
  return o;
}

TEST(gesture_tap_swipe_and_easing) {
  auto tap = player(R"({"strokes":[{"points":[{"t":0,"x":10,"y":20},{"t":80,"x":10,"y":20}]}]})");
  CHECK_EQ(kinds(tap.step(0)), "down1 ");
  auto still = tap.step(40);  // held still: still reported on the 120 Hz clock, at the same place
  CHECK_EQ(kinds(still), "move move move move ");
  CHECK(std::abs(still.back().t - 100.0 / 3) < 1e-6 && still.back().fingers[0].x == 10 && still.back().fingers[0].y == 20);
  CHECK(!tap.done());
  auto up = tap.step(100);
  CHECK(kinds(up).size() >= 9 && kinds(up).substr(kinds(up).size() - 9) == "move up1 ");  // at its last point, then it lifts
  CHECK_EQ(up.back().t, 80);
  CHECK_EQ(up.back().fingers.size(), size_t(1));  // the lifting finger, where it lifts
  CHECK(tap.done());
  CHECK_EQ(tap.nextEventTime(), -1);
  auto timed = player(R"({"strokes":[{"points":[{"t":0,"x":0,"y":0},{"t":60,"x":0,"y":0}]},{"points":[{"t":160,"x":0,"y":0},{"t":220,"x":0,"y":0}]}]})");
  CHECK_EQ(timed.nextEventTime(), 0);
  timed.step(0);
  CHECK_EQ(timed.nextEventTime(), 60);
  timed.step(70);
  CHECK_EQ(timed.nextEventTime(), 160);
  // A stroke shorter than a frame: down and up in one step, in that order.
  auto quick = player(R"({"strokes":[{"points":[{"t":10,"x":0,"y":0},{"t":20,"x":0,"y":0}]}]})");
  CHECK_EQ(kinds(quick.step(50)), "down1 move up1 ");
  // Linear and eased swipes.
  auto lin = player(R"({"strokes":[{"points":[{"t":0,"x":0,"y":0},{"t":100,"x":100,"y":-200}]}]})");
  lin.step(0);
  auto m = lin.step(25);
  CHECK_EQ(kinds(m), "move move move ");
  CHECK(std::fabs(m.back().fingers[0].x - 25) < 1e-9 && std::fabs(m.back().fingers[0].y + 50) < 1e-9);
  auto eo = player(R"({"strokes":[{"points":[{"t":0,"x":0,"y":0},{"t":100,"x":100,"y":0,"ease":"ease-out"}]}]})");
  eo.step(0);
  CHECK(std::fabs(eo.step(50).back().fingers[0].x - 75) < 1e-9);
  auto ei = player(R"({"strokes":[{"points":[{"t":0,"x":0,"y":0},{"t":100,"x":100,"y":0,"ease":"ease-in"}]}]})");
  ei.step(0);
  CHECK(std::fabs(ei.step(50).back().fingers[0].x - 25) < 1e-9);
  // A path: up 100, down 100 (continuous, one finger), then lift.
  auto path = player(R"({"strokes":[{"points":[{"t":0,"x":50,"y":300},{"t":100,"x":50,"y":200},{"t":200,"x":50,"y":300}]}]})");
  path.step(0);
  CHECK(std::fabs(path.step(100).back().fingers[0].y - 200) < 1e-9);
  CHECK(std::fabs(path.step(150).back().fingers[0].y - 250) < 1e-9);
  auto end = kinds(path.step(250));
  CHECK(end.size() >= 9 && end.substr(end.size() - 9) == "move up1 ");
}

TEST(gesture_samples_at_120_hz_between_slow_frames) {
  // A display running at 20 fps (50 ms frames): the finger is still reported every 8.3 ms, each at
  // its own time and place, as a touchscreen does.
  auto sw = player(R"({"strokes":[{"points":[{"t":0,"x":0,"y":400},{"t":300,"x":0,"y":100}]}]})");
  sw.step(0);
  auto a = sw.step(50);
  CHECK(a.size() >= 6);
  double prev = 0;
  bool spaced = true, placed = true;
  for (auto &x : a) {
    spaced = spaced && x.type == gs::Action::Move && x.t - prev <= 8.34 && x.t > prev;
    placed = placed && std::fabs(x.fingers[0].y - (400 - x.t)) < 1e-6;
    prev = x.t;
  }
  CHECK(spaced);
  CHECK(placed);
  // A 120 Hz display: the platform asks for 240 samples a second.
  auto fast = player(R"({"sampleHz":240,"strokes":[{"points":[{"t":0,"x":0,"y":400},{"t":300,"x":0,"y":100}]}]})");
  fast.step(0);
  auto f = fast.step(50);
  CHECK(f.size() >= 12);
  double fp = 0;
  bool fastSpaced = true;
  for (auto &x : f) { fastSpaced = fastSpaced && x.t - fp <= 4.2; fp = x.t; }
  CHECK(fastSpaced);
  {
    gs::Plan bad;
    std::string err;
    CHECK(!gs::parse(Json::parse(R"({"sampleHz":5,"strokes":[{"points":[{"t":0,"x":0,"y":0}]}]})"), bad, err));
  }
  // A long stall is bounded: no burst of thousands of samples.
  auto st = player(R"({"strokes":[{"points":[{"t":0,"x":0,"y":0},{"t":60000,"x":0,"y":0}]}]})");
  st.step(0);
  CHECK(st.step(30000).size() <= 482);
}

TEST(gesture_two_fingers_pinch_and_cancel) {
  auto pinch = player(R"({"strokes":[
    {"points":[{"t":0,"x":150,"y":300},{"t":200,"x":100,"y":300}]},
    {"points":[{"t":0,"x":250,"y":300},{"t":200,"x":300,"y":300}]}]})");
  auto first = pinch.step(0);
  CHECK_EQ(kinds(first), "down1 down2 ");
  CHECK_EQ(first[0].fingers.size(), size_t(1));
  CHECK_EQ(first[1].fingers.size(), size_t(2));
  auto mv = tail(pinch.step(100));
  CHECK_EQ(kinds(mv), "move ");
  CHECK_EQ(mv[0].fingers.size(), size_t(2));
  CHECK(std::fabs((mv[0].fingers[1].x - mv[0].fingers[0].x) - 150) < 1e-9);
  auto end = tail(pinch.step(250));
  CHECK_EQ(kinds(end), "move up1 up2 ");  // both fingers reach their end points, then lift
  CHECK(std::fabs((end[0].fingers[1].x - end[0].fingers[0].x) - 200) < 1e-9);
  CHECK_EQ(end[1].fingers.size(), size_t(2));  // finger 2 is still down when 1 lifts
  CHECK_EQ(end[2].fingers.size(), size_t(1));
  // A second finger joins while the first moves, and lifts first.
  auto join = player(R"({"strokes":[
    {"points":[{"t":0,"x":0,"y":0},{"t":300,"x":0,"y":300}]},
    {"points":[{"t":100,"x":200,"y":0},{"t":200,"x":200,"y":100}]}]})");
  CHECK_EQ(runs(join.step(0)), "down1 ");
  CHECK_EQ(runs(join.step(150)), "move down2 move ");  // samples of finger 1, then 2 joins
  CHECK_EQ(runs(join.step(250)), "move up2 move ");
  CHECK_EQ(runs(join.step(250)), "");  // the same instant again: nothing new
  CHECK_EQ(runs(join.step(300)), "move up1 ");
  auto cancel = player(R"({"strokes":[{"points":[{"t":0,"x":0,"y":0},{"t":50,"x":0,"y":10}],"cancel":true}]})");
  CHECK_EQ(runs(cancel.step(60)), "down1 move cancel1 ");
}

TEST(gesture_tap_counts_like_the_platforms) {
  auto counts = [](const std::string &json) {
    gs::Plan p;
    std::string err;
    CHECK(gs::parse(Json::parse(json), p, err));
    std::string o;
    for (auto &s : p.strokes) o += std::to_string(s.tapCount);
    return o;
  };
  CHECK_EQ(counts(R"({"strokes":[{"points":[{"t":0,"x":100,"y":100},{"t":60,"x":100,"y":100}]},
                                  {"points":[{"t":160,"x":104,"y":98},{"t":220,"x":104,"y":98}]},
                                  {"points":[{"t":320,"x":100,"y":100},{"t":380,"x":100,"y":100}]}]})"), "123");
  CHECK_EQ(counts(R"({"strokes":[{"points":[{"t":0,"x":100,"y":100},{"t":60,"x":100,"y":100}]},
                                  {"points":[{"t":500,"x":100,"y":100},{"t":560,"x":100,"y":100}]}]})"), "11");  // too slow
  CHECK_EQ(counts(R"({"strokes":[{"points":[{"t":0,"x":100,"y":100},{"t":60,"x":100,"y":100}]},
                                  {"points":[{"t":160,"x":200,"y":100},{"t":220,"x":200,"y":100}]}]})"), "11");  // too far
  CHECK_EQ(counts(R"({"strokes":[{"points":[{"t":0,"x":100,"y":100},{"t":900,"x":100,"y":100}]},
                                  {"points":[{"t":1000,"x":100,"y":100},{"t":1060,"x":100,"y":100}]}]})"), "11");  // long press first
  CHECK_EQ(counts(R"({"strokes":[{"points":[{"t":0,"x":100,"y":100},{"t":60,"x":100,"y":200}]},
                                  {"points":[{"t":100,"x":100,"y":100},{"t":160,"x":100,"y":100}]}]})"), "11");  // first was a swipe
  // The second tap of a double tap reports its count on the down.
  auto dbl = player(R"({"strokes":[{"points":[{"t":0,"x":5,"y":5},{"t":50,"x":5,"y":5}]},{"points":[{"t":150,"x":5,"y":5},{"t":200,"x":5,"y":5}]}]})");
  auto all = dbl.step(300);
  CHECK_EQ(kinds(all), "down1 move up1 down2 move up2 ");
  CHECK_EQ(all[3].tapCount, 2);
}

TEST(gesture_simultaneous_strokes_land_before_they_lift) {
  // Two one-point strokes at the same moment (a two-finger tap): both fingers down, then both up.
  auto two = player(R"({"strokes":[{"points":[{"t":0,"x":10,"y":10}]},{"points":[{"t":0,"x":200,"y":10}]}]})");
  auto all = two.step(0);
  std::string k = kinds(all);
  CHECK(k.rfind("down1 down2 ", 0) == 0);
  CHECK(k.find("up1") != std::string::npos && k.find("up2") != std::string::npos);
  CHECK(k.find("up") > k.find("down2"));
  CHECK(two.done());
  // A zero-length stroke beside one that starts with it is not its earlier tap: no double tap.
  gs::Plan p;
  std::string err;
  CHECK(gs::parse(Json::parse(R"({"strokes":[{"points":[{"t":0,"x":10,"y":10}]},{"points":[{"t":0,"x":12,"y":10},{"t":60,"x":12,"y":10}]}]})"), p, err));
  CHECK_EQ(p.strokes[0].tapCount, 1);
  CHECK_EQ(p.strokes[1].tapCount, 1);
}

TEST(gesture_rejects_bad_specs) {
  auto err = [](const std::string &json) {
    gs::Plan p;
    std::string e;
    gs::parse(Json::parse(json), p, e);
    return e;
  };
  CHECK(!err("{}").empty());
  CHECK(!err(R"({"strokes":[]})").empty());
  CHECK(!err(R"({"strokes":[{"points":[]}]})").empty());
  CHECK(!err(R"({"strokes":[{"points":[{"t":10,"x":0,"y":0},{"t":5,"x":0,"y":0}]}]})").empty());
  CHECK(!err(R"({"strokes":[{"points":[{"t":0,"x":"a","y":0}]}]})").empty());
  CHECK(!err(R"({"strokes":[{"points":[{"t":0,"x":0,"y":0,"ease":"bounce"}]}]})").empty());
  CHECK(!err(R"({"strokes":[{"points":[{"t":-1,"x":0,"y":0}]}]})").empty());
  CHECK(!err(R"({"strokes":[{"points":[{"t":200000,"x":0,"y":0}]}]})").empty());
  std::string eleven = R"({"strokes":[)";
  for (int i = 0; i < 11; i++) eleven += std::string(i ? "," : "") + R"({"points":[{"t":0,"x":0,"y":0}]})";
  CHECK(!err(eleven + "]}").empty());
  char *e = nullptr;
  CHECK(UiTreeQueryGestureCreate("not json", &e) == nullptr);
  CHECK(e != nullptr);
  UiTreeQueryFree(e);
}

TEST(gesture_random_plans_keep_platform_invariants) {
  // Any plan, stepped at irregular frame times: every finger goes down once, then ends once; moves
  // only report fingers that are down; times never go backwards; the C ABI agrees.
  uint64_t seed = 77;
  auto rnd = [&]() {
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    return double(seed >> 11) / double(1ULL << 53);
  };
  for (int c = 0; c < 400; c++) {
    std::string json = R"({"strokes":[)";
    int n = 1 + int(rnd() * 4);
    for (int i = 0; i < n; i++) {
      double t = rnd() * 300;
      json += std::string(i ? "," : "") + R"({"cancel":)" + (rnd() < 0.2 ? "true" : "false") + R"(,"points":[)";
      int pts = 1 + int(rnd() * 5);
      for (int k = 0; k < pts; k++) {
        t += rnd() < 0.3 ? 0 : rnd() * 120;
        char buf[160];
        std::snprintf(buf, sizeof buf, R"(%s{"t":%.3f,"x":%.2f,"y":%.2f,"ease":"%s"})", k ? "," : "", t, rnd() * 400, rnd() * 800,
                      rnd() < 0.5 ? "linear" : "ease-out");
        json += buf;
      }
      json += "]}";
    }
    json += "]}";
    gs::Plan plan;
    std::string err;
    CHECK(gs::parse(Json::parse(json), plan, err));
    gs::Player p(plan);
    std::vector<int> state(plan.strokes.size(), 0);
    double clock = 0, lastT = -1;
    bool ok = true;
    for (int guard = 0; guard < 10000 && !p.done(); guard++) {
      clock += 4 + rnd() * 40;
      for (auto &a : p.step(clock)) {
        ok = ok && a.t >= lastT - 1e-9;
        lastT = a.t;
        if (a.type == gs::Action::Down) { ok = ok && state[a.pointer - 1] == 0; state[a.pointer - 1] = 1; }
        else if (a.type == gs::Action::Up || a.type == gs::Action::Cancel) {
          ok = ok && state[a.pointer - 1] == 1;
          ok = ok && (a.type == gs::Action::Cancel) == plan.strokes[a.pointer - 1].cancel;
          state[a.pointer - 1] = 2;
        }
        for (auto &f : a.fingers) ok = ok && state[f.id - 1] >= 1;
      }
    }
    for (int s : state) ok = ok && s == 2;
    if (!ok) std::fprintf(stderr, "  plan %d broke an invariant: %s\n", c, json.c_str());
    CHECK(ok);
    // The C ABI plays the same plan to the end.
    void *g = UiTreeQueryGestureCreate(json.c_str(), nullptr);
    CHECK(g != nullptr);
    char *r = UiTreeQueryGestureStep(g, 1e6);
    CHECK(Json::parse(r).get("done")->b);
    UiTreeQueryFree(r);
    UiTreeQueryGestureFree(g);
  }
}

TEST(trace_drops_during_uitq_reads_are_attributed) {
  tr::Decoded d;
  d.refreshHz = 60;
  d.durationMs = 600;
  for (double t = 0; t <= 600; t += 1000.0 / 60) if (!(t > 101 && t < 150) && !(t > 401 && t < 450)) d.vsyncMs.push_back(t);
  tr::Event e;
  e.t = 148;
  e.kind = tr::KNative;
  e.name = "uitq";
  tr::Value read, ui;
  read.type = tr::FStr;
  read.str = "layers";
  ui.type = tr::FNum;
  ui.num = 40;  // 108..148 on the main thread: the first hole; the second is the app's
  e.fields.emplace_back("read", read);
  e.fields.emplace_back("uiMs", ui);
  d.events.push_back(e);
  Json a = tr::analyze(d);
  const Json *drops = a.get("frames")->get("drops");
  CHECK(drops && drops->a.size() == 2);
  if (drops && drops->a.size() == 2) {
    CHECK_EQ(str(drops->a[0].get("uitqRead")), "layers");
    CHECK(drops->a[1].get("uitqRead") == nullptr);
  }
  CHECK_EQ(a.get("frames")->get("droppedDuringUitqReads")->n, 2);
  CHECK(hasFinding(a, "dropped-by-uitq"));
  // The C ABI stores a read in running recordings only.
  tr::reset();
  UiTreeQueryTraceToolRead("layers", 12, 3);  // nothing running: ignored
  traceCmd(R"J({"action":"start","tag":"tool"})J");
  UiTreeQueryTraceToolRead("layers", 12, 3);
  Json dump = traceCmd(R"J({"action":"dump","tag":"tool","raw":true})J");
  int reads = 0;
  for (auto &ev : dump.get("events")->a) reads += ev.get("name")->s == "uitq";
  CHECK_EQ(reads, 1);
  tr::reset();
}

TEST(a_played_gesture_writes_its_finger_timeline_into_a_running_trace) {
  tr::reset();
  traceCmd(R"J({"action":"start","tag":"g"})J");
  char *err = nullptr;
  void *pl = UiTreeQueryGestureCreate(R"({"strokes":[{"points":[{"t":0,"x":100,"y":600},{"t":200,"x":100,"y":200}]}]})", &err);
  CHECK(pl != nullptr);
  for (double t : {0.0, 100.0, 250.0}) std::free(UiTreeQueryGestureStep(pl, t));
  UiTreeQueryGestureFree(pl);
  Json dump = traceCmd(R"J({"action":"dump","tag":"g","raw":true})J");
  std::vector<const Json *> g;
  for (auto &ev : dump.get("events")->a) if (ev.get("name")->s == "gesture") g.push_back(&ev);
  CHECK_EQ(g.size(), size_t(2));
  if (g.size() == 2) {
    CHECK_EQ(str(at(g[0], {"data", "phase"})), "down");
    CHECK_EQ(str(at(g[1], {"data", "phase"})), "up");
    CHECK_EQ(num(at(g[1], {"data", "vy"})), -2000);  // 400 pt in 200 ms, released moving
  }
  tr::reset();
}

// A large screen: `rows` list rows, each a pressable row view with a label and an icon, in a scroll
// view taller than the screen. Returns {native, react}.
std::pair<std::string, std::string> bigScreen(int rows) {
  const char *press = R"(,"handlers":["onStartShouldSetResponder","onResponderGrant","onResponderRelease"])";
  std::string kids;
  std::vector<std::string> fibers = {fiber(-1, 3, nullptr, 0, "null")};
  fibers.push_back(fiber(0, 5, "RCTScrollView", 2, R"({"testID":"list"})", arr4(0, 0, 400, 800)));
  for (int i = 0; i < rows; i++) {
    int tag = 10 + i * 3;
    double y = i * 56;
    std::string label = nv(tag + 1, 16, y + 8, 300, 20, R"(,"order":)" + std::to_string(i * 3 + 2) + R"(,"contents":true)");
    std::string icon = nv(tag + 2, 360, y + 16, 24, 24, R"(,"order":)" + std::to_string(i * 3 + 3) + R"(,"backgroundColor":"#3B5BFDFF")");
    if (!kids.empty()) kids += ",";
    kids += nv(tag, 0, y, 400, 56, R"(,"order":)" + std::to_string(i * 3 + 1) + R"(,"backgroundColor":"#FFFFFFFF")", label + "," + icon);
    int base = (int)fibers.size();
    fibers.push_back(fiber(1, 5, "RCTView", tag, "{\"testID\":\"row-" + std::to_string(i) + "\"}", arr4(0, y, 400, 56), press));
    fibers.push_back(fiber(base, 5, "RCTText", tag + 1, "{}", arr4(16, y + 8, 300, 20)));
    fibers.push_back(fiber(base, 5, "RCTView", tag + 2, "{}", arr4(360, y + 16, 24, 24)));
  }
  std::string native = window(nv(2, 0, 0, 400, 800, R"(,"scroll":true,"order":0)", kids));
  std::string r = "{\"error\":null,\"nodes\":[";
  for (size_t i = 0; i < fibers.size(); i++) r += (i ? "," : "") + fibers[i];
  return {native, r + "]}"};
}

TEST(large_screens_answer_within_a_budget) {
  // Relative to parsing the inputs (so the bound holds on slow and fast machines, with sanitizers).
  auto [native, r] = bigScreen(std::getenv("UITQ_ROWS") ? std::atoi(std::getenv("UITQ_ROWS")) : 1000);
  if (const char *dump = std::getenv("UITQ_DUMP")) {
    std::FILE *f = std::fopen((std::string(dump) + ".native.json").c_str(), "w"); std::fputs(native.c_str(), f); std::fclose(f);
    f = std::fopen((std::string(dump) + ".react.json").c_str(), "w"); std::fputs(r.c_str(), f); std::fclose(f);
  }
  auto t0 = std::chrono::steady_clock::now();
  for (int k = 0; k < 3; k++) { Json a = Json::parse(native); Json b = Json::parse(r); (void)a; (void)b; }
  double parseMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 3;
  auto timed = [&](const char *cmd) {
    auto s0 = std::chrono::steady_clock::now();
    Json j = query(cmd, R"({"visibleOnly":false})", native, r);
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s0).count();
  };
  double measureMs = timed("measure"), coveredMs = timed("covered"), touchMs = timed("touchmap");
  std::fprintf(stderr, "  1000 rows: parse %.1f ms, measure %.1f ms, covered %.1f ms, touchmap %.1f ms\n", parseMs, measureMs, coveredMs, touchMs);
  CHECK(measureMs < 40 * parseMs);
  CHECK(coveredMs < 40 * parseMs);
  CHECK(touchMs < 40 * parseMs);
}

TEST(trace_view_animations_are_reported) {
  tr::Decoded d;
  d.refreshHz = 60;
  d.durationMs = 800;
  auto ev = [&](double t, bool running) {
    tr::Event e;
    e.t = t;
    e.kind = tr::KNative;
    e.name = "screen";
    tr::Value n, r;
    n.type = tr::FStr;
    n.str = "viewAnimation";
    r.type = tr::FBool;
    r.num = running ? 1 : 0;
    e.fields.emplace_back("event", n);
    e.fields.emplace_back("running", r);
    d.events.push_back(e);
  };
  ev(100, true);
  ev(400, false);
  Json a = tr::analyze(d);
  CHECK(hasFinding(a, "view-animation"));
}

TEST(motion_randomized_programs_are_recovered) {
  // Random sequences of 1-4 motions with random curves, gaps (or jumps) and rates; each motion must
  // come back as one segment with its from, to and duration.
  std::vector<sim::Curve> curves = {sim::linear(), sim::cssEaseOut(), sim::cssEaseInOut(), sim::quadIn(), sim::cubicOut(), sim::quadInOut()};
  unsigned seed = 12345;
  auto rnd = [&]() { seed = seed * 1103515245 + 12345; return (seed >> 8) % 10000 / 10000.0; };
  int missed = 0, cases = 0;
  for (int k = 0; k < 1200; k++) {
    sim::Options o;
    o.hz = rnd() < 0.5 ? 60 : 120;
    // Half the programs as rendered views on a 1/3 pt pixel grid, a third with dropped frames.
    if (rnd() < 0.5) {
      o.kind = tr::KSample;
      o.pixel = 1.0 / 3;
    }
    if (rnd() < 0.33) {
      int at = 10 + int(rnd() * 60), n = 1 + int(rnd() * 3);
      for (int i = 0; i < n; i++) o.drop.push_back(at + i);
    }
    std::vector<sim::Motion> ms;
    double t = 50, v = std::round(rnd() * 400 - 200);
    int n = 1 + int(rnd() * 4);
    for (int i = 0; i < n; i++) {
      double dur = 150 + std::round(rnd() * 500);
      double to = v + (rnd() < 0.5 ? -1 : 1) * (40 + std::round(rnd() * 300));
      ms.push_back({t, dur, v, to, curves[size_t(rnd() * curves.size()) % curves.size()]});
      // Next motion: after a rest of 150-400 ms, or back to back with a jump.
      // A jump must be distinguishable in principle: well above the next motion's first frame step
      // (an ease-out that starts at full speed right after a rest looks the same as a smaller jump).
      bool jump = rnd() < 0.3;
      // An animation shows its end value on the first frame at or after its end; the next one starts on
      // the frame after that, which shows its start value (set, then animated).
      double iv = 1000.0 / o.hz;
      t = std::ceil((t + dur) / iv - 1e-9) * iv + iv + (jump ? 0 : std::round((150 + rnd() * 250) / iv) * iv);
      v = jump ? to + (rnd() < 0.5 ? -1 : 1) * (50 + std::round(rnd() * 100)) : to;
    }
    // Frames dropped right at a motion's start or end hide what no analysis could know: skip those.
    // So are jumps no larger than the next motion's own first frame step (an ease-out that starts at
    // full speed right after the previous one looks the same as a jump of that size).
    bool hidden = false;
    for (size_t i = 0; i + 1 < ms.size(); i++) {
      double iv = 1000.0 / o.hz;
      bool backToBack = ms[i + 1].start - (ms[i].start + ms[i].duration) < 2.5 * iv;
      double firstStep = std::fabs(ms[i + 1].to - ms[i + 1].from) * ms[i + 1].curve.f(std::min(1.0, iv / ms[i + 1].duration));
      if (backToBack && std::fabs(ms[i + 1].from - ms[i].to) < 2.5 * firstStep) hidden = true;
    }
    for (int f : o.drop) {
      double ft = f * 1000.0 / o.hz;
      for (auto &m : ms) hidden = hidden || std::fabs(ft - m.start) < 3.5 * 1000.0 / o.hz || std::fabs(ft - (m.start + m.duration)) < 3.5 * 1000.0 / o.hz;
    }
    if (hidden) continue;
    Json a = tr::analyze(sim::run(ms, o));
    const Json *s = sim::series(a, o.kind == tr::KSample ? "view:box.translateY" : "style:box.translateY");
    cases++;
    bool ok = s && s->get("segments")->a.size() == ms.size();
    std::string why;
    for (size_t i = 0; ok && i < ms.size(); i++) {
      // Dropped frames can hide a motion's first or last frames: allow 3 % of its amplitude then.
      double tol = o.drop.empty() ? 1.0 : std::max(1.0, 0.03 * std::fabs(ms[i].to - ms[i].from));
      why = sim::mismatch(s->get("segments")->a[i], ms[i], o.hz, tol, 3 + double(o.drop.size()), o.pixel);
      ok = why.empty();
    }
    if (!ok) {
      if (missed < 6) {
        if (!why.empty()) std::fprintf(stderr, "  %s\n", why.c_str());
        std::fprintf(stderr, "  case %d (%g Hz%s, %zu dropped):", k, o.hz, o.pixel > 0 ? ", 1/3 pt" : "", o.drop.size());
        for (auto &m : ms) std::fprintf(stderr, " [%g+%g %g->%g %s]", m.start, m.duration, m.from, m.to, m.curve.family.c_str());
        std::fprintf(stderr, " got %zu segments\n", s ? s->get("segments")->a.size() : 0);
        if (s) for (auto &x : s->get("segments")->a) std::fprintf(stderr, "    [%g-%g %g->%g]\n", x.get("start")->n, x.get("end")->n, x.get("from")->n, x.get("to")->n);
      }
      missed++;
    }
  }
  if (missed) std::fprintf(stderr, "  %d of %d random programs not recovered\n", missed, cases);
  std::fprintf(stderr, "  %d of 1200 random programs were observable and checked\n", cases);
  CHECK(cases >= 900);  // the ambiguity filters must not hide most of the programs
  CHECK_EQ(missed, 0);
}

// A launch as the app records it (steady ms): process start at base, RN marks, mounts.
static Json startupRun(int run, double base, double bundle, double lastMount, bool warmup = false, double load = 2) {
  std::string mounts;
  for (double t = base + bundle + 100; t <= base + lastMount; t += 50) mounts += (mounts.empty() ? "" : ",") + std::to_string(t);
  std::string rec = R"({"now":)" + std::to_string(base + lastMount + 2000) + R"(,"marks":{"processStart":)" + std::to_string(base) +
                    R"(,"appDelegate":)" + std::to_string(base + 40) + R"(},"reactNative":{"appStartupStart":)" + std::to_string(base + 60) +
                    R"(,"runJSBundleStart":)" + std::to_string(base + bundle) + R"(},"mounts":[)" + mounts + "]}";
  return Json::parse(R"({"run":)" + std::to_string(run) + R"(,"warmup":)" + (warmup ? "true" : "false") + R"(,"load":)" + std::to_string(load) +
                     R"(,"record":)" + rec + "}");
}

TEST(startup_analysis_finds_milestones_phases_ready_and_outliers) {
  // Mounts every 50 ms from 100 ms after the bundle runs to the last one given.
  std::vector<Json> runs{startupRun(0, 1000, 900, 2000, true), startupRun(1, 5000, 300, 1200), startupRun(2, 9000, 300, 1250),
                         startupRun(3, 13000, 300, 1150), startupRun(4, 17000, 300, 1200), startupRun(5, 21000, 900, 3000, false, 9)};
  Json r = uitq::startup::analyze(runs);
  CHECK_EQ(num(r.get("counted")), 5);  // the warm-up is left out
  const Json *ms = r.get("milestones");
  CHECK(ms && ms->a.size() == 5);
  if (ms && ms->a.size() == 5) {
    CHECK_EQ(str(ms->a[0].get("key")), "processStart");
    CHECK_EQ(str(ms->a[2].get("key")), "reactNativeStart");  // React Native's markers, one milestone at the earliest
    CHECK_EQ(str(ms->a[4].get("key")), "ready");
    CHECK_EQ(num(at(&ms->a[4], {"at", "median"})), 1200);  // the last mount before a second of quiet
  }
  // The slowest phase: first mount -> ready (about 0.8 s of mounting), named for people.
  CHECK_EQ(str(at(r.get("slowestPhase"), {"label"})), "first mount of the app's views → screen ready");
  // Run 5: far slower than the rest, on a much busier host.
  const Json *runs5 = &r.get("perRun")->a[5];
  std::string notes = runs5->get("notes") ? runs5->get("notes")->dump() : "";
  CHECK(notes.find("outlier: much slower") != std::string::npos);
  CHECK(notes.find("much busier") != std::string::npos);
  // A record taken while still mounting has no ready.
  std::vector<Json> early{Json::parse(R"({"run":1,"record":{"now":1500,"marks":{"processStart":1000},"mounts":[1400,1450]}})")};
  Json e = uitq::startup::analyze(early);
  CHECK_EQ(num(e.get("counted")), 1);  // counted for its milestones, without a ready
  CHECK_EQ(num(e.get("settled")), 0);
  CHECK(e.get("perRun")->a[0].dump().find("still rendering") != std::string::npos);
  CHECK(e.get("milestones")->dump().find("firstMount") != std::string::npos);
  CHECK(e.get("milestones")->dump().find("\"ready\"") == std::string::npos);
}

TEST(startup_ready_follows_react_not_animation_frames_and_failed_runs_do_not_count) {
  // Budgets: the empty root mounts first; React commits the app at 1000 and its content at 1800 (after
  // a fetch shorter than the quiet time); an animation then mounts a frame every 16 ms until 4700,
  // which React did not render.
  std::string mounts = "300,1010,1810";
  for (int t = 1826; t <= 4700; t += 16) mounts += "," + std::to_string(t);
  std::string rec = R"({"now":8000,"bundleStart":600,"marks":{"processStart":0},"reactNative":{"appStartupStart":400,"runJSBundleStart":400.0001},"reactCommits":[1000,1800],"mounts":[)" + mounts + "]}";
  std::vector<Json> runs{Json::parse(R"({"run":1,"record":)" + rec + "}"), Json::parse(R"({"run":2,"record":)" + rec + "}"),
                         Json::parse(R"({"run":3,"failed":"Render Error: boom","record":)" + rec + "}")};
  Json r = uitq::startup::analyze(runs);
  CHECK_EQ(num(r.get("counted")), 2);
  CHECK_EQ(num(r.get("failed")), 1);
  std::string m = r.get("milestones")->dump();
  auto med = [&](const char *key) {
    for (auto &x : r.get("milestones")->a) if (str(x.get("key")) == key) return num(at(&x, {"at", "median"}));
    return -1.0;
  };
  CHECK_EQ(med("bundleStart"), 600);
  CHECK_EQ(med("firstReactCommit"), 1000);
  CHECK_EQ(med("firstMount"), 1010);  // not the empty root's 300
  CHECK_EQ(med("ready"), 1810);       // React's last commit, on screen; not the animation's end
  CHECK(r.get("perRun")->a[2].dump().find("failed: Render Error: boom") != std::string::npos);
}

TEST(startup_ready_ignores_props_only_commits_and_finds_the_main_content) {
  // An Expo Router app: React's first commit is the router's shell (5 views), the layout and screen
  // come at 1600 (120 views; a slow first render there), content after a fetch at 2200 (40 views);
  // then Reanimated pushes animated values to React until 4000 (no views created).
  std::string commits = "1000,1600,2200", created = "5,120,40", mounts = "1005,1605,2205";
  for (int t = 2300; t <= 4000; t += 100) {
    commits += "," + std::to_string(t);
    created += ",0";
    mounts += "," + std::to_string(t + 5);
  }
  std::string rec = R"({"now":9000,"marks":{"processStart":0},"reactCommits":[)" + commits + R"(],"reactCreated":[)" + created + R"(],"mounts":[)" + mounts + "]}";
  std::vector<Json> runs{Json::parse(R"({"run":1,"record":)" + rec + "}"), Json::parse(R"({"run":2,"record":)" + rec + "}")};
  Json r = uitq::startup::analyze(runs);
  auto med = [&](const char *key) {
    for (auto &x : r.get("milestones")->a) if (str(x.get("key")) == key) return num(at(&x, {"at", "median"}));
    return -1.0;
  };
  CHECK_EQ(med("firstReactCommit"), 1000);
  CHECK_EQ(med("mainContent"), 1600);
  CHECK_EQ(med("ready"), 2205);  // the last commit that created views, on screen
  // A plain app whose first commit is its content: no separate main-content milestone.
  std::string plain = R"({"now":9000,"marks":{"processStart":0},"reactCommits":[1000,1200],"reactCreated":[300,2],"mounts":[1005,1205]})";
  Json p = uitq::startup::analyze({Json::parse(R"({"run":1,"record":)" + plain + "}")});
  CHECK(p.get("milestones")->dump().find("mainContent") == std::string::npos);
}

TEST(startup_runs_a_few_ms_apart_are_not_outliers) {
  // lib-test: readies within 78 ms (2551-2629) were called "much faster than the others".
  std::vector<Json> runs;
  int k = 0;
  for (double last : {2600.0, 2600.0, 2600.0, 2550.0, 2550.0}) {
    std::string rec = R"({"now":)" + std::to_string(last + 3000) + R"(,"marks":{"processStart":0},"mounts":[1000,)" + std::to_string(last) + "]}";
    runs.push_back(Json::parse(R"({"run":)" + std::to_string(++k) + R"(,"record":)" + rec + "}"));
  }
  Json r = uitq::startup::analyze(runs);
  CHECK(r.get("perRun")->dump().find("outlier") == std::string::npos);
}

TEST(startup_moments_logged_together_are_one_milestone) {
  // iOS logs React Native's start, runtime and bundle markers in the same microsecond.
  std::string rec = R"({"now":5000,"marks":{"processStart":0},"reactNative":{"appStartupStart":500.0004,"initReactRuntimeStart":500.0002,"runJSBundleStart":500.0001},"mounts":[900,950]})";
  std::vector<Json> runs{Json::parse(R"({"run":1,"record":)" + rec + "}"), Json::parse(R"({"run":2,"record":)" + rec + "}")};
  Json r = uitq::startup::analyze(runs);
  const Json *ms = r.get("milestones");
  CHECK(ms && ms->a.size() == 4);
  if (ms && ms->a.size() == 4) CHECK_EQ(str(ms->a[1].get("label")), "React Native starts");
  for (auto &p : r.get("phases")->a) CHECK(num(at(&p, {"ms", "median"})) > 0);
}

TEST(startup_compare_says_faster_only_beyond_the_runs_spread) {
  std::vector<Json> a{startupRun(1, 0, 300, 1200), startupRun(2, 9000, 300, 1250), startupRun(3, 19000, 300, 1150)};
  std::vector<Json> b{startupRun(1, 0, 300, 900), startupRun(2, 9000, 300, 950), startupRun(3, 19000, 300, 850)};
  std::vector<Json> c{startupRun(1, 0, 300, 1250), startupRun(2, 9000, 300, 1200), startupRun(3, 19000, 300, 1150)};
  Json ra = uitq::startup::analyze(a), rb = uitq::startup::analyze(b), rc = uitq::startup::analyze(c);
  Json ab = uitq::startup::compare(ra, rb);
  CHECK_EQ(str(ab.get("verdict")), "faster");
  CHECK_EQ(num(ab.get("readyChange")), -300);
  CHECK_EQ(str(uitq::startup::compare(ra, rc).get("verdict")), "within noise");
  // lib-test's false regression: a tight set (2540-2575) then a noisier one, +128 ms (5 %) with the
  // same code; and the host's load very different between the two.
  auto set = [](std::vector<double> lasts, double load) {
    std::vector<Json> v;
    int k = 0;
    for (double last : lasts) {
      std::string rec = R"({"now":)" + std::to_string(last + 3000) + R"(,"marks":{"processStart":0},"mounts":[)" + std::to_string(last - 500) + "," + std::to_string(last) + "]}";
      v.push_back(Json::parse(R"({"run":)" + std::to_string(++k) + R"(,"load":)" + std::to_string(load) + R"(,"record":)" + rec + "}"));
    }
    return uitq::startup::analyze(v);
  };
  // lib-test's exact Android pair: +127.9 ms, 0.2 ms over the 5 % floor; a rank test says p = 0.1.
  Json t0 = set({2563, 2574, 2540, 2554, 2543}, 17), u0 = set({2506, 2650, 2716, 2779, 2682}, 15);
  Json tu0 = uitq::startup::compare(t0, u0);
  CHECK_EQ(str(tu0.get("verdict")), "within noise");
  CHECK(num(tu0.get("pValue")) > 0.05);
  Json t1 = set({2540, 2550, 2560, 2565, 2575}, 20.6), u1 = set({2506, 2650, 2690, 2760, 2779}, 9);
  Json tu = uitq::startup::compare(t1, u1);
  CHECK_EQ(str(tu.get("verdict")), "within noise");
  CHECK(tu.get("loadDiffers") && tu.get("loadDiffers")->b);
  // A real +400 ms stays slower.
  CHECK_EQ(str(uitq::startup::compare(t1, set({2940, 2950, 2960, 2965, 2975}, 20)).get("verdict")), "slower");
}

int main() {
  for (auto &[name, fn] : tests()) {
    int before = failures;
    fn();
    std::printf("%s %s\n", failures == before ? "ok  " : "FAIL", name);
  }
  std::printf("\n%d checks, %d failed, %zu tests\n", checks, failures, tests().size());
  return failures ? 1 : 0;
}
