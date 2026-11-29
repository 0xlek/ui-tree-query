#pragma once

// The React fiber walk and the actions, through JSI only (no Fabric types): on the JS thread, with
// the app's runtime. Unit-tested against a host Hermes (test/cpp/jsi_test.cpp).
#include "Json.hpp"

#include <jsi/jsi.h>

#include <string>

namespace uitq::react {

/// {error?, nodes: [{parent, kind, type?, tag?, props?, text?, rootTag?, handlers?, pressState?}]},
/// in pre-order, reading only what `cmd` needs. Never throws; app getters are never called.
Json walk(facebook::jsi::Runtime &rt, const std::string &cmd);

/// {action: tap|scroll|route, testID?, tag?, index?, to?, x?, y?, animated?} -> JSON reply text.
/// tap calls the element's (or nearest ancestor's) onPress directly; scroll sends the ScrollView
/// its own command; route reads the navigation state. Never throws.
std::string action(facebook::jsi::Runtime &rt, const Json &params);

} // namespace uitq::react
