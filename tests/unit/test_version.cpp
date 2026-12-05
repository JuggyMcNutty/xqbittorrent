#include "core/version.hpp"
#include "test.hpp"

TEST(client_name_is_xqbittorrent) { CHECK_EQ(xqb::client_name(), "xqbittorrent"); }
TEST(client_version_starts_with_v) { CHECK(xqb::client_version().starts_with("v")); }
