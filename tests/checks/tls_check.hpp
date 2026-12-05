#pragma once

#include <string>

namespace xqb::checks {

// Boost.Asio's ssl on wolfSSL's OpenSSL layer, as libtorrent's HTTPS trackers and web seeds use it: resolves host,
// connects to port 443, verifies the server's chain against ca_file (PEM) and its name (SNI + hostname check), sends
// a GET for path and reads the status line. report has the protocol, cipher and status.
bool tls_https_get(const std::string &host, const std::string &path, const std::string &ca_file, std::string *report);

// The same handshake against a local TLS server made in-process (a self-signed certificate, accepted on loopback),
// so it runs without a network: checks the client and server sides of the stream.
bool tls_loopback(std::string *report);

} // namespace xqb::checks
