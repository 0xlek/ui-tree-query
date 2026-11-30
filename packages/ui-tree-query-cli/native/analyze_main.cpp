// uitq-analyze: the server's `uitq perf` analyzer. Reads a session's chunks (one JSON chunk per
// line) on stdin and prints the report (JSON) on stdout. Built by the uitq server from these
// sources (Json, PerfWire, PerfAnalyze) the first time it needs it.
#include "PerfWire.hpp"

#include <iostream>
#include <string>

int main() {
  using namespace uitq;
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
