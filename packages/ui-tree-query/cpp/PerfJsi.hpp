#pragma once

#include <jsi/jsi.h>

namespace uitq::perf {

/// Installs `global.__uitqPerf` ({on, commit}) and wraps React's commit callback once, so committed
/// roots reach the recorder while a recording runs. JS thread. False when React's DevTools hook is
/// missing (no renders can be recorded then).
bool installJsi(facebook::jsi::Runtime &rt);

/// Turns render recording on or off in the runtime (JS thread).
void setOn(facebook::jsi::Runtime &rt, bool on);

} // namespace uitq::perf
