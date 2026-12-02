#include "PerfWire.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <unordered_set>

namespace uitq::perf {

namespace {

Json num(double v) { return Json::number(v); }

double getNum(const Json &o, const char *k, double d = 0) {
  const Json *v = o.get(k);
  return v && v->isNum() && std::isfinite(v->n) ? v->n : d;
}

std::string getStr(const Json &o, const char *k) {
  const Json *v = o.get(k);
  return v && v->isStr() ? v->s : std::string();
}

bool getBool(const Json &o, const char *k) {
  const Json *v = o.get(k);
  return v && v->t == Json::T::Bool && v->b;
}

const std::vector<Json> &getArr(const Json &o, const char *k) {
  static const std::vector<Json> none;
  const Json *v = o.get(k);
  return v && v->isArr() ? v->a : none;
}

Json ints(const std::vector<int> &v) {
  Json a = Json::array();
  for (int x : v) a.push(num(x));
  return a;
}

std::vector<int> intsOf(const std::vector<Json> &a) {
  std::vector<int> out;
  for (auto &x : a) {
    if (x.isNum() && std::isfinite(x.n)) out.push_back(int(x.n));
  }
  return out;
}

Json renderJson(const Render &r) {
  Json o = Json::object();
  o.set("y", Json::string(r.type));
  if (!r.owner.empty()) o.set("o", Json::string(r.owner));
  o.set("k", num(r.kind));
  o.set("c", num(r.cause));
  if (!r.keys.empty()) {
    Json k = Json::array();
    for (auto &x : r.keys) k.push(Json::string(x));
    o.set("p", std::move(k));
  }
  if (!r.hosts.empty()) o.set("h", ints(r.hosts));
  if (!r.own.empty()) o.set("w", ints(r.own));
  if (r.actualMs >= 0) o.set("a", num(r.actualMs));
  if (r.selfMs >= 0) o.set("s", num(r.selfMs));
  if (r.parent >= 0) o.set("u", num(r.parent));
  if (r.memo) o.set("m", Json::boolean(true));
  return o;
}

Render renderOf(const Json &o) {
  Render r;
  r.type = componentName(getStr(o, "y"));
  r.owner = componentName(getStr(o, "o"));
  r.kind = int(getNum(o, "k"));
  r.cause = uint8_t(getNum(o, "c"));
  for (auto &k : getArr(o, "p")) {
    if (k.isStr()) r.keys.push_back(k.s);
  }
  r.hosts = intsOf(getArr(o, "h"));
  r.own = intsOf(getArr(o, "w"));
  r.actualMs = getNum(o, "a", -1);
  r.selfMs = getNum(o, "s", -1);
  r.parent = int(getNum(o, "u", -1));
  r.memo = getBool(o, "m");
  return r;
}

Json commitJson(const Commit &c) {
  Json o = Json::object();
  o.set("t0", num(c.t0));
  o.set("t1", num(c.t1));
  o.set("mt", num(c.mountT));
  o.set("sf", num(c.surface));
  o.set("src", num(c.source));
  o.set("af", num(double(c.affected)));
  o.set("cl", num(double(c.cloned)));
  o.set("n", num(double(c.nodes)));
  Json ms = Json::array();
  for (auto &m : c.mutations) {
    Json e = Json::array();
    e.push(num(m.type));
    e.push(num(m.tag));
    e.push(num(m.parent));
    e.push(Json::string(m.component));
    e.push(num(m.what));
    if (m.move >= 0) {
      e.push(num(std::round(double(m.move) * 100) / 100));
      if (m.dx != 0 || m.dy != 0 || m.dw != 0 || m.dh != 0) {
        e.push(num(std::round(double(m.dx) * 100) / 100));
        e.push(num(std::round(double(m.dy) * 100) / 100));
      }
      if (m.dw != 0 || m.dh != 0) {
        e.push(num(std::round(double(m.dw) * 100) / 100));
        e.push(num(std::round(double(m.dh) * 100) / 100));
      }
    }
    ms.push(std::move(e));
  }
  o.set("m", std::move(ms));
  o.set("tc", ints(c.touched));
  o.set("tq", ints(c.touchedContent));
  return o;
}

Commit commitOf(const Json &o) {
  Commit c;
  c.t0 = getNum(o, "t0");
  c.t1 = getNum(o, "t1");
  c.mountT = getNum(o, "mt", -1);
  c.surface = int(getNum(o, "sf"));
  c.source = int(getNum(o, "src"));
  c.affected = size_t(std::max(0.0, getNum(o, "af")));
  c.cloned = size_t(std::max(0.0, getNum(o, "cl")));
  c.nodes = size_t(std::max(0.0, getNum(o, "n")));
  for (auto &e : getArr(o, "m")) {
    if (!e.isArr() || e.a.size() < 5) continue;
    Mutation m;
    m.type = uint8_t(e.a[0].isNum() ? e.a[0].n : 0);
    m.tag = int(e.a[1].isNum() ? e.a[1].n : 0);
    m.parent = int(e.a[2].isNum() ? e.a[2].n : -1);
    m.component = e.a[3].isStr() ? e.a[3].s : "";
    m.what = uint8_t(e.a[4].isNum() ? e.a[4].n : 0);
    if (e.a.size() > 5 && e.a[5].isNum() && e.a[5].n >= 0) m.move = float(e.a[5].n);
    if (e.a.size() > 7 && e.a[6].isNum() && e.a[7].isNum() && std::isfinite(e.a[6].n) && std::isfinite(e.a[7].n)) {
      m.dx = float(e.a[6].n);
      m.dy = float(e.a[7].n);
    }
    if (e.a.size() > 9 && e.a[8].isNum() && e.a[9].isNum() && std::isfinite(e.a[8].n) && std::isfinite(e.a[9].n)) {
      m.dw = float(e.a[8].n);
      m.dh = float(e.a[9].n);
    }
    c.mutations.push_back(std::move(m));
  }
  c.touched = intsOf(getArr(o, "tc"));
  c.touchedContent = intsOf(getArr(o, "tq"));
  return c;
}

} // namespace

Json toJson(const Chunk &c) {
  Json o = Json::object();
  o.set("v", num(1));
  o.set("session", Json::string(c.session));
  o.set("tag", Json::string(c.tag));
  o.set("proc", num(c.proc));
  o.set("seq", num(double(c.seq)));
  o.set("t0", num(c.t0));
  o.set("t1", num(c.t1));
  o.set("wall", num(c.wall));
  if (!c.begins.empty()) o.set("begins", Json::string(c.begins));
  if (!c.begins.empty() && c.beganT >= 0) o.set("began", num(c.beganT));
  if (c.final) {
    o.set("final", Json::boolean(true));
    o.set("stopT", num(c.stopT));
  }
  if (c.truncated) o.set("truncated", Json::boolean(true));
  if (c.dropped) o.set("dropped", num(double(c.dropped)));
  Json marks = Json::array();
  for (auto &m : c.marks) {
    Json e = Json::array();
    e.push(num(m.t));
    e.push(Json::string(m.what));
    e.push(num(double(m.id)));
    marks.push(std::move(e));
  }
  o.set("marks", std::move(marks));
  Json un = Json::array();
  for (auto id : c.unmarks) un.push(num(double(id)));
  o.set("unmarks", std::move(un));
  if (!c.jsLags.empty()) {
    Json jl = Json::array();
    for (auto &l : c.jsLags) {
      Json e = Json::array();
      e.push(num(l.t));
      e.push(num(l.ms));
      jl.push(std::move(e));
    }
    o.set("jl", std::move(jl));
  }
  Json rs = Json::array();
  for (auto &rc : c.renders) {
    Json e = Json::object();
    e.set("t", num(rc.t));
    e.set("sf", num(rc.surface));
    e.set("w", num(rc.walkMs));
    if (rc.truncated) e.set("x", Json::boolean(true));
    if (rc.dev) e.set("dv", Json::boolean(true));
    if (rc.devOnly) e.set("dvo", Json::boolean(true));
    if (!rc.devTags.empty()) {
      Json dt = Json::array();
      for (int t : rc.devTags) dt.push(num(double(t)));
      e.set("dt", std::move(dt));
    }
    if (!rc.origins.empty()) {
      Json og = Json::array();
      for (auto &x : rc.origins) og.push(Json::string(x));
      e.set("o", std::move(og));
    }
    Json list = Json::array();
    for (auto &r : rc.renders) list.push(renderJson(r));
    e.set("r", std::move(list));
    rs.push(std::move(e));
  }
  o.set("renders", std::move(rs));
  if (!c.names.empty()) {
    Json ns = Json::array();
    for (auto &[type, tags] : c.names) {
      Json e = Json::array();
      e.push(Json::string(type));
      e.push(ints(tags));
      ns.push(std::move(e));
    }
    o.set("names", std::move(ns));
  }
  Json cs = Json::array();
  for (auto &cm : c.commits) cs.push(commitJson(cm));
  o.set("commits", std::move(cs));
  return o;
}

Chunk chunkFromJson(const Json &o) {
  if (!o.isObj() || getNum(o, "v") != 1) throw std::runtime_error("not a perf chunk (v1)");
  Chunk c;
  c.session = getStr(o, "session");
  if (c.session.empty()) throw std::runtime_error("perf chunk without a session");
  c.tag = getStr(o, "tag");
  double proc = getNum(o, "proc", -1), seq = getNum(o, "seq", -1);
  if (proc < 0 || seq < 0 || proc > 1e6 || seq > 1e12) throw std::runtime_error("perf chunk without proc / seq");
  c.proc = uint32_t(proc);
  c.seq = uint64_t(seq);
  c.t0 = getNum(o, "t0");
  c.t1 = getNum(o, "t1");
  c.wall = getNum(o, "wall");
  c.begins = getStr(o, "begins");
  c.beganT = getNum(o, "began", -1);
  c.final = getBool(o, "final");
  c.stopT = getNum(o, "stopT", -1);
  c.truncated = getBool(o, "truncated");
  c.dropped = uint64_t(std::max(0.0, getNum(o, "dropped")));
  for (auto &e : getArr(o, "marks")) {
    if (!e.isArr() || e.a.size() < 3 || !e.a[0].isNum() || !e.a[1].isStr() || !e.a[2].isNum()) continue;
    c.marks.push_back({e.a[0].n, e.a[1].s, uint64_t(std::max(0.0, e.a[2].n))});
  }
  for (auto &e : getArr(o, "jl")) {
    if (e.isArr() && e.a.size() >= 2 && e.a[0].isNum() && e.a[1].isNum() && e.a[1].n >= 0 && e.a[1].n < 600000 && c.jsLags.size() < 20000)
      c.jsLags.push_back({e.a[0].n, e.a[1].n});
  }
  for (auto &e : getArr(o, "unmarks")) {
    if (e.isNum() && e.n >= 0) c.unmarks.push_back(uint64_t(e.n));
  }
  for (auto &e : getArr(o, "renders")) {
    if (!e.isObj()) continue;
    RenderCommit rc;
    rc.t = getNum(e, "t");
    rc.surface = int(getNum(e, "sf", -1));
    rc.walkMs = getNum(e, "w");
    rc.truncated = getBool(e, "x");
    rc.dev = getBool(e, "dv");
    rc.devOnly = getBool(e, "dvo");
    for (auto &x : getArr(e, "dt")) if (x.isNum() && x.n > 0 && x.n < 2e9 && rc.devTags.size() < 400) rc.devTags.push_back(int(x.n));
    for (auto &x : getArr(e, "o")) {
      if (x.isStr()) rc.origins.push_back(x.s);
    }
    for (auto &r : getArr(e, "r")) {
      if (!r.isObj()) continue;
      Render x = renderOf(r);
      // The recorder writes a component before those inside it: a parent is an earlier one. Anything
      // else (a corrupt or skewed chunk) would index past the list.
      if (x.parent < 0 || size_t(x.parent) >= rc.renders.size()) x.parent = -1;
      rc.renders.push_back(std::move(x));
    }
    c.renders.push_back(std::move(rc));
  }
  for (auto &e : getArr(o, "commits")) {
    if (e.isObj()) c.commits.push_back(commitOf(e));
  }
  for (auto &e : getArr(o, "names")) {
    if (!e.isArr() || e.a.size() < 2 || !e.a[0].isStr() || !e.a[1].isArr()) continue;
    std::string type = componentName(e.a[0].s);
    if (!type.empty()) c.names.push_back({type, intsOf(e.a[1].a)});
  }
  return c;
}

Session assemble(std::vector<Chunk> chunks, uint64_t *gaps) {
  std::sort(chunks.begin(), chunks.end(), [](const Chunk &a, const Chunk &b) { return a.proc != b.proc ? a.proc < b.proc : a.seq < b.seq; });
  chunks.erase(std::unique(chunks.begin(), chunks.end(), [](const Chunk &a, const Chunk &b) { return a.proc == b.proc && a.seq == b.seq; }), chunks.end());
  Session s;
  uint64_t missing = 0;
  if (chunks.empty()) {
    if (gaps) *gaps = 0;
    return s;
  }
  s.tag = chunks.front().tag;
  std::unordered_set<uint64_t> unmarked;
  for (auto &c : chunks) {
    for (auto id : c.unmarks) unmarked.insert(id);
  }
  double shift = 0;
  double endShifted = 0, endWall = 0;
  bool first = true, final = false;
  long lastProc = -1;
  uint64_t expect = 0;
  std::vector<double> reloads;  // when each reload resumed recording (shifted)
  for (auto &c : chunks) {
    uint64_t gap = 0;
    if (long(c.proc) != lastProc) {
      // A new process: its clock restarts; its times follow the previous process's.
      if (!first) {
        // The wall clock says how long the app was gone: the new process's times follow after it.
        double downMs = std::max(0.0, (c.wall - (c.t1 - c.t0)) - endWall);
        shift = endShifted + std::max(1.0, downMs) - c.t0;
        s.restarts.push_back({c.t0 + shift, downMs, "restart"});
        s.marks.push_back({c.t0 + shift, "app restarted, recording resumed", 0});
      } else {
        s.start = c.t0;
      }
      gap = c.seq;
      lastProc = long(c.proc);
      expect = c.seq + 1;
    } else {
      if (c.seq > expect) gap = c.seq - expect;
      expect = c.seq + 1;
      if (c.begins == "reload") reloads.push_back((c.beganT >= 0 ? c.beganT : c.t0) + shift);
    }
    // A chunk the app could not store used up its number too: one lost chunk is one gap, not two.
    missing += std::max<uint64_t>(gap, c.dropped);
    first = false;
    if (c.truncated) s.truncated = true;
    for (auto &m : c.marks) {
      if (!unmarked.count(m.id)) s.marks.push_back({m.t + shift, m.what, m.id});
    }
    for (auto &l : c.jsLags) s.jsLags.push_back({l.t + shift, l.ms});
    for (auto &[type, tags] : c.names) {
      for (int t : tags) s.names[t] = type;  // a later snapshot (after a restart) wins: tags are reused
    }
    for (auto &rc : c.renders) {
      RenderCommit r = rc;
      r.t += shift;
      if (r.truncated) s.truncated = true;
      s.renders.push_back(std::move(r));
    }
    for (auto &cm : c.commits) {
      Commit k = cm;
      k.t0 += shift;
      k.t1 += shift;
      if (k.mountT >= 0) k.mountT += shift;
      s.commits.push_back(std::move(k));
    }
    endShifted = std::max(endShifted, c.t1 + shift);
    endWall = c.wall;
    if (c.final) {
      final = true;
      s.stop = (c.stopT >= 0 ? c.stopT : c.t1) + shift;
    }
  }
  s.running = !final;
  if (!final) s.stop = endShifted;
  std::sort(s.commits.begin(), s.commits.end(), [](const Commit &a, const Commit &b) { return a.t0 < b.t0; });
  std::sort(s.renders.begin(), s.renders.end(), [](const RenderCommit &a, const RenderCommit &b) { return a.t < b.t; });
  // A reload starts where the old tree was torn down (one commit deleting a whole surface, before or
  // just after the new runtime resumed recording); until the new JS renders, nothing React does is seen.
  for (double resumed : reloads) {
    double at = resumed;
    const Commit *teardown = nullptr;
    for (auto &c : s.commits) {
      if (c.t0 < resumed - 60000 || c.t0 > resumed + 5000 || c.mutations.size() < 10) continue;
      size_t removes = 0;  // a teardown deletes and removes (iOS adds an update of the root)
      for (auto &m : c.mutations) removes += m.type == 2 || m.type == 8;
      if (removes * 10 < c.mutations.size() * 9) continue;
      if (c.t0 < resumed) {
        // The old JS still rendered well after it: not the teardown (its own unmount follows at once).
        bool rendered = false;
        for (auto &rc : s.renders) rendered = rendered || (rc.t > c.t1 + 100 && rc.t < resumed && !rc.renders.empty());
        if (rendered) continue;
      }
      if (!teardown || std::abs(c.t0 - resumed) < std::abs(teardown->t0 - resumed)) teardown = &c;
    }
    if (teardown) at = std::min(at, teardown->t0 - 0.01);
    double back = resumed;
    for (auto &rc : s.renders) {
      if (rc.t >= resumed && !rc.renders.empty()) {  // the new JS's first render
        back = std::max(rc.t, at);
        break;
      }
    }
    s.restarts.push_back({at, std::max(0.0, back - at), "reload"});
    s.marks.push_back({at, "app reloaded, recording resumed", 0});
  }
  std::sort(s.restarts.begin(), s.restarts.end(), [](const Restart &a, const Restart &b) { return a.t < b.t; });
  if (gaps) *gaps = missing;
  return s;
}

} // namespace uitq::perf
