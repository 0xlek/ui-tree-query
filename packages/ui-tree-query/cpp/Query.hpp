#pragma once

#include "Json.hpp"

#include <string>

namespace uitq {

/// Joins the native view snapshot with the React dump (`raw`: {error, nodes}) and applies `cmd`.
Json buildQuery(const std::string &cmd, const Json &params, Json native, const Json &raw, const std::string &error);

} // namespace uitq
