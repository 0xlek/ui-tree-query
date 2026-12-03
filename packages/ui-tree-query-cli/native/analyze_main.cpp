// uitq-analyze: the server's analyzer. Reads JSON lines on stdin and prints the report (JSON) on
// stdout. Built by the uitq server from these sources (Json, PerfWire, PerfAnalyze, StartupAnalyze, FramesAnalyze)
// the first time it needs it.
//   uitq-analyze                         a perf session's chunks, one per line
//   uitq-analyze startup [quietMs]       `uitq startup` runs, one per line
//   uitq-analyze startup-compare         two startup reports (before, after), one per line
//   uitq-analyze frames                  one `uitq frames` recording
#include "FramesAnalyze.hpp"
#include "PerfWire.hpp"
#include "StartupAnalyze.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

std::vector<uitq::Json> readLines() {
  std::vector<uitq::Json> out;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
    try {
      out.push_back(uitq::Json::parse(line));
    } catch (...) {
    }
  }
  return out;
}

}  // namespace

int main(int argc, char **argv) {
  using namespace uitq;
  std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "startup") {
    startup::Options o;
    if (argc > 2) o.quietMs = std::max(50.0, std::atof(argv[2]));
    std::cout << startup::analyze(readLines(), o).dump() << "\n";
    return 0;
  }
  if (mode == "frames") {
    auto lines = readLines();
    if (lines.size() != 1) {
      std::cerr << "frames needs one recording\n";
      return 2;
    }
    std::cout << frames::analyze(lines[0]).dump() << "\n";
    return 0;
  }
  if (mode == "startup-compare") {
    auto reports = readLines();
    if (reports.size() != 2) {
      std::cerr << "startup-compare needs two reports\n";
      return 2;
    }
    std::cout << startup::compare(reports[0], reports[1]).dump() << "\n";
    return 0;
  }
  std::vector<perf::Chunk> chunks;
  uint64_t bad = 0;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
    try {
      chunks.push_back(perf::chunkFromJson(Json::parse(line)));
    } catch (...) {
      bad++;
    }
  }
  uint64_t gaps = 0;
  perf::Session s = perf::assemble(std::move(chunks), &gaps);
  perf::attributeToolTime(s);
  Json out = perf::analyze(s);
  out.set("ok", Json::boolean(true));
  if (gaps) out.set("missingChunks", Json::number(double(gaps)));
  if (bad) out.set("unreadableChunks", Json::number(double(bad)));
  std::cout << out.dump() << "\n";
  return 0;
}
