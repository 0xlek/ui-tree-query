#include "PerfSpool.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace uitq::perf {

namespace {

bool writeFile(const std::string &path, const std::string &body) {
  std::string tmp = path + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(body.data(), std::streamsize(body.size()));
    f.flush();
    if (!f) {
      f.close();
      std::error_code ec;
      fs::remove(tmp, ec);
      return false;
    }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);  // atomic: a reader sees the whole file or none
  if (ec) fs::remove(tmp, ec);
  return !ec;
}

std::optional<std::string> readFile(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return std::nullopt;
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

std::string safe(const std::string &s) {
  std::string out;
  for (char ch : s) out += (std::isalnum((unsigned char)ch) || ch == '-' || ch == '_') ? ch : '_';
  return out.substr(0, 80);
}

double wallNow() {
  return std::chrono::duration<double, std::milli>(std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace

std::string Spool::nameOf(const std::string &session, uint32_t proc, uint64_t seq) {
  char b[64];
  std::snprintf(b, sizeof b, "-p%06u-s%010llu.json", proc, (unsigned long long)seq);
  return "c-" + safe(session) + b;
}

bool Spool::configure(const std::string &dir) {
  std::lock_guard<std::mutex> lock(mu_);
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (!fs::is_directory(dir, ec)) return false;
  dir_ = dir;
  files_.clear();
  bytes_ = 0;
  inFlight_.clear();
  for (auto &e : fs::directory_iterator(dir, ec)) {
    std::string name = e.path().filename().string();
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".tmp") == 0) {
      fs::remove(e.path(), ec);  // a write the process did not finish
    } else if (name.rfind("c-", 0) == 0) {
      files_.insert(name);
      bytes_ += uint64_t(e.file_size(ec));
    }
  }
  cv_.notify_all();
  return true;
}

bool Spool::configured() {
  std::lock_guard<std::mutex> lock(mu_);
  return !dir_.empty();
}

std::optional<Spool::State> Spool::readState() {
  std::string dir;
  {
    std::lock_guard<std::mutex> lock(mu_);
    dir = dir_;
  }
  if (dir.empty()) return std::nullopt;
  auto text = readFile(dir + "/state.json");
  if (!text) return std::nullopt;
  try {
    Json j = Json::parse(*text);
    const Json *session = j.get("session");
    if (!session || !session->isStr() || session->s.empty()) return std::nullopt;
    State s;
    s.session = session->s;
    if (auto t = j.get("tag"); t && t->isStr()) s.tag = t->s;
    if (auto p = j.get("proc"); p && p->isNum() && p->n >= 0) s.proc = uint32_t(p->n);
    if (auto w = j.get("wall"); w && w->isNum()) s.wall = w->n;
    return s;
  } catch (...) {
    return std::nullopt;
  }
}

bool Spool::writeState(const State &s) {
  std::string dir;
  {
    std::lock_guard<std::mutex> lock(mu_);
    dir = dir_;
  }
  if (dir.empty()) return false;
  Json j = Json::object();
  j.set("session", Json::string(s.session));
  j.set("tag", Json::string(s.tag));
  j.set("proc", Json::number(s.proc));
  j.set("wall", Json::number(s.wall > 0 ? s.wall : wallNow()));
  return writeFile(dir + "/state.json", j.dump());
}

void Spool::clearState() {
  std::lock_guard<std::mutex> lock(mu_);
  if (dir_.empty()) return;
  std::error_code ec;
  fs::remove(dir_ + "/state.json", ec);
}

bool Spool::write(Chunk c) {
  std::unique_lock<std::mutex> lock(mu_);
  if (dir_.empty()) return false;
  if (bytes_ >= kMaxBytes || files_.size() >= kMaxFiles) {
    dropped_++;
    return false;
  }
  c.dropped += dropped_;
  std::string body = toJson(c).dump();
  std::string name = nameOf(c.session, c.proc, c.seq);
  std::string dir = dir_;
  lock.unlock();
  bool ok = writeFile(dir + "/" + name, body);  // outside the lock: the sender keeps going
  lock.lock();
  if (!ok) {
    dropped_++;  // no space (or no storage): said in the next chunk, never silently
    return false;
  }
  dropped_ = 0;
  if (dir_ == dir && files_.insert(name).second) bytes_ += body.size();
  cv_.notify_all();
  return true;
}

bool Spool::next(int timeoutMs, std::string *body) {
  std::unique_lock<std::mutex> lock(mu_);
  // Free to send: nothing in flight, or what was has had no ack for too long (sent again).
  auto ready = [&] {
    bool stale = !inFlight_.empty() && std::chrono::steady_clock::now() - inFlightAt_ > std::chrono::milliseconds(ackTimeoutMs_);
    return !dir_.empty() && (inFlight_.empty() || stale) && !files_.empty();
  };
  if (!cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs), ready)) return false;
  while (!files_.empty()) {
    std::string name = *files_.begin();
    auto text = readFile(dir_ + "/" + name);
    if (text) {
      inFlight_ = name;
      inFlightAt_ = std::chrono::steady_clock::now();
      if (body) *body = std::move(*text);
      return true;
    }
    files_.erase(files_.begin());  // gone (deleted by hand): skip it
  }
  return false;
}

void Spool::ack(const std::string &session, uint32_t proc, uint64_t seq) {
  std::lock_guard<std::mutex> lock(mu_);
  std::string name = nameOf(session, proc, seq);
  if (dir_.empty()) return;
  std::error_code ec;
  auto size = fs::file_size(dir_ + "/" + name, ec);
  if (files_.erase(name)) {
    if (!ec) bytes_ -= std::min<uint64_t>(bytes_, size);
    fs::remove(dir_ + "/" + name, ec);
  }
  if (inFlight_ == name) inFlight_.clear();
  cv_.notify_all();
}

void Spool::resend() {
  std::lock_guard<std::mutex> lock(mu_);
  inFlight_.clear();
  cv_.notify_all();
}

size_t Spool::pending() {
  std::lock_guard<std::mutex> lock(mu_);
  return files_.size();
}

} // namespace uitq::perf
