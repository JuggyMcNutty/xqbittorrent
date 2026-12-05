// Shared by the host unit tests and the console test title (tests/console/console_test.cpp).
#include "asio_check.hpp"

#include <array>
#include <atomic>
#include <format>
#include <functional>
#include <memory>
#include <thread>

#include <boost/asio.hpp>

namespace xqb::checks {

namespace asio = boost::asio;
using asio::ip::tcp;

bool asio_echo(int clients, std::string *report)
{
	asio::io_context io;
	tcp::acceptor acceptor(io, tcp::endpoint(asio::ip::address_v4::any(), 0));
	const auto port = acceptor.local_endpoint().port();
	std::atomic<int> echoed{ 0 };
	std::atomic<int> posted{ 0 };
	std::string first_error;
	constexpr int kPosts = 50;

	std::function<void()> accept = [&] {
		acceptor.async_accept([&](boost::system::error_code ec, tcp::socket s) {
			if (ec)
				return;
			auto sock = std::make_shared<tcp::socket>(std::move(s));
			auto buf = std::make_shared<std::array<char, 64>>();
			sock->async_read_some(asio::buffer(*buf), [sock, buf](boost::system::error_code ec, std::size_t n) {
				if (!ec)
					asio::async_write(*sock, asio::buffer(buf->data(), n), [sock, buf](auto, auto) {});
			});
			accept();
		});
	};
	accept();

	// Clients connect in waves of kWave (a new one as each finishes), as peers arrive, rather than all at once:
	// XAM's listen backlog is small.
	constexpr int kWave = 16;
	std::atomic<int> next{ 0 };
	std::function<void()> start_one = [&] {
		const int i = next++;
		if (i >= clients)
			return;
		auto c = std::make_shared<tcp::socket>(io);
		auto rb = std::make_shared<std::array<char, 64>>();
		c->async_connect({ asio::ip::make_address_v4("127.0.0.1"), port }, [&, c, rb, i](boost::system::error_code ec) {
			if (ec) {
				if (first_error.empty())
					first_error = std::format("connect {}: {}", i, ec.message());
				start_one();
				return;
			}
			auto msg = std::make_shared<std::string>(std::format("hello {}", i));
			asio::async_write(*c, asio::buffer(*msg), [&, c, rb, msg](boost::system::error_code ec, std::size_t) {
				if (ec) {
					start_one();
					return;
				}
				asio::async_read(*c, asio::buffer(rb->data(), msg->size()),
					[&, c, rb, msg](boost::system::error_code ec, std::size_t n) {
						if (!ec && std::string(rb->data(), n) == *msg)
							echoed++;
						start_one();
					});
			});
		});
	};
	for (int i = 0; i < kWave; i++)
		start_one();

	std::thread poster([&] {
		for (int i = 0; i < kPosts; i++)
			asio::post(io, [&] { posted++; });
	});
	asio::steady_timer deadline(io, std::chrono::seconds(20));
	asio::steady_timer tick(io);
	const auto started = std::chrono::steady_clock::now();
	std::function<void()> check = [&] {
		if (echoed == clients && posted == kPosts) {
			io.stop();
			return;
		}
		tick.expires_after(std::chrono::milliseconds(20));
		tick.async_wait([&](auto) { check(); });
	};
	check();
	deadline.async_wait([&](auto) { io.stop(); });
	io.run();
	poster.join();
	const auto ms =
		std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
	const bool ok = echoed == clients && posted == kPosts;
	if (report)
		*report = std::format("echoed {}/{}, posted {}/{}, {} ms{}{}", echoed.load(), clients, posted.load(), kPosts,
			ms, first_error.empty() ? "" : "; ", first_error);
	return ok;
}

} // namespace xqb::checks
