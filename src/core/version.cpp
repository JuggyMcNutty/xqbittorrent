#include "core/version.hpp"

#include "xqb/version.h"

namespace xqb {

std::string_view client_name() { return kClientName; }
std::string_view client_version() { return kVersion; }

} // namespace xqb
