// Shared by the host unit tests and the console test title. Uses the same Boost.Asio ssl stream libtorrent does
// (wolfSSL's OpenSSL layer).
#include "tls_check.hpp"

#include <chrono>
#include <format>
#include <thread>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>

#include "net/identity.hpp"

namespace xqb::checks {

namespace asio = boost::asio;
namespace ssl = asio::ssl;
using asio::ip::tcp;

bool tls_https_get(const std::string &host, const std::string &path, const std::string &ca_file, std::string *report)
{
	try {
		asio::io_context io;
		ssl::context ctx(ssl::context::tls_client);
		ctx.load_verify_file(ca_file);
		ctx.set_verify_mode(ssl::verify_peer);
		ssl::stream<tcp::socket> stream(io, ctx);
		if (!SSL_set_tlsext_host_name(stream.native_handle(), host.c_str()))
			throw std::runtime_error("SNI");
		stream.set_verify_callback(ssl::host_name_verification(host));
		tcp::resolver resolver(io);
		const auto start = std::chrono::steady_clock::now();
		asio::connect(stream.next_layer(), resolver.resolve(host, "443"));
		stream.handshake(ssl::stream_base::client);
		const std::string request = std::format("GET {} HTTP/1.1\r\nHost: {}\r\nConnection: close\r\n\r\n", path, host);
		asio::write(stream, asio::buffer(request));
		asio::streambuf response;
		boost::system::error_code ec;
		asio::read_until(stream, response, "\r\n", ec);
		std::istream in(&response);
		std::string status_line;
		std::getline(in, status_line);
		if (!status_line.empty() && status_line.back() == '\r')
			status_line.pop_back();
		const auto ms =
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
		*report = std::format("{} {} {}, \"{}\", {} ms", host, SSL_get_version(stream.native_handle()),
			SSL_get_cipher_name(stream.native_handle()), status_line, ms);
		return status_line.starts_with("HTTP/1.1 ") || status_line.starts_with("HTTP/1.0 ");
	} catch (const std::exception &e) {
		*report = std::format("{}: {}", host, e.what());
		return false;
	}
}

bool tls_loopback(std::string *report)
{
	try {
		std::string error;
		auto id = Identity::generate_ecdsa_p256(&error, "localhost");
		if (!id) {
			*report = "certificate: " + error;
			return false;
		}
		const std::string cert = id->cert_pem(), key = id->key_pem();

		asio::io_context io;
		ssl::context server_ctx(ssl::context::tls_server);
		server_ctx.use_certificate_chain(asio::buffer(cert));
		server_ctx.use_private_key(asio::buffer(key), ssl::context::pem);
		ssl::context client_ctx(ssl::context::tls_client);
		client_ctx.add_certificate_authority(asio::buffer(cert));
		client_ctx.set_verify_mode(ssl::verify_peer);

		tcp::acceptor acceptor(io, tcp::endpoint(asio::ip::address_v4::any(), 0));
		const auto port = acceptor.local_endpoint().port();
		std::string server_got, client_got, failure;

		ssl::stream<tcp::socket> server(io, server_ctx);
		acceptor.async_accept(server.next_layer(), [&](boost::system::error_code ec) {
			if (ec) {
				failure = "accept: " + ec.message();
				return;
			}
			server.async_handshake(ssl::stream_base::server, [&](boost::system::error_code ec) {
				if (ec) {
					failure = "server handshake: " + ec.message();
					return;
				}
				auto buf = std::make_shared<std::array<char, 16>>();
				asio::async_read(server, asio::buffer(*buf, 5), [&, buf](boost::system::error_code ec, std::size_t n) {
					if (ec) {
						failure = "server read: " + ec.message();
						return;
					}
					server_got.assign(buf->data(), n);
					asio::async_write(server, asio::buffer("world", 5), [](auto, auto) {});
				});
			});
		});

		ssl::stream<tcp::socket> client(io, client_ctx);
		client.set_verify_callback(ssl::host_name_verification("localhost"));
		std::array<char, 16> cbuf{};
		client.next_layer().async_connect({ asio::ip::make_address_v4("127.0.0.1"), port },
			[&](boost::system::error_code ec) {
				if (ec) {
					failure = "connect: " + ec.message();
					return;
				}
				client.async_handshake(ssl::stream_base::client, [&](boost::system::error_code ec) {
					if (ec) {
						failure = "client handshake: " + ec.message();
						return;
					}
					asio::async_write(client, asio::buffer("hello", 5), [&](boost::system::error_code ec, std::size_t) {
						if (ec)
							return;
						asio::async_read(client, asio::buffer(cbuf.data(), 5),
							[&](boost::system::error_code ec, std::size_t n) {
								if (!ec)
									client_got.assign(cbuf.data(), n);
								io.stop();
							});
					});
				});
			});
		asio::steady_timer deadline(io, std::chrono::seconds(30));
		deadline.async_wait([&](auto) { io.stop(); });
		const auto start = std::chrono::steady_clock::now();
		io.run();
		const auto ms =
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
		const bool ok = server_got == "hello" && client_got == "world";
		*report = ok ? std::format("{} {}, {} ms", SSL_get_version(client.native_handle()),
						   SSL_get_cipher_name(client.native_handle()), ms)
					 : (failure.empty() ? std::string("timed out") : failure);
		return ok;
	} catch (const std::exception &e) {
		*report = e.what();
		return false;
	}
}

} // namespace xqb::checks
