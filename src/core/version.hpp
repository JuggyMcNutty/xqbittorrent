#pragma once

#include <string_view>

namespace xqb {

// The name and version reported by the WebUI API and the UI.
std::string_view client_name();
std::string_view client_version();

} // namespace xqb
