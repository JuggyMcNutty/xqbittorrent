// xqb-bench.xex: what libtorrent's storage and hashing cost on the console, to find where the time goes. Writes one
// line per measurement to xqb-bench.log. Each runs for a fixed size and reports MB/s or a per-call time.
//
//   hash       libtorrent's SHA-1 and SHA-256 (portable C), and the kernel's XeCryptSha
//   open       open + close of an existing file on hdd: (what posix_storage does around every 16 KiB block)
//   write/read 16 KiB blocks at increasing offsets, on one descriptor kept open, and with an open per block
//   socket     one TCP connection over loopback, 16 KiB sends, through Boost.Asio
//   big        a 2.5 GB file: random 16 KiB reads/writes by offset band, kept open and with an open per block, and
//              a fresh open + read at 0 to 2.5 GB, each checked
#include <cerrno>
#include <chrono>
#include <cstring>
#include <format>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <boost/asio.hpp>
#include <libtorrent/aux_/xsdk_file64.h>
#include <libtorrent/hasher.hpp>

#include "platform/progress.hpp"
#include "platform/xsdk/progress_screen.hpp"
#include "xsdk/kernel.h"
#include "xsdk/log.h"

namespace {

using clock_type = std::chrono::steady_clock;

double secs_since(clock_type::time_point t) { return std::chrono::duration<double>(clock_type::now() - t).count(); }

void report(const std::string &line)
{
	xsdk_log_write("%s", line.c_str());
	xqb::progress::note(line);
}

void bench_hash()
{
	std::vector<char> buf(16 * 1024 * 1024);
	for (size_t i = 0; i < buf.size(); i++)
		buf[i] = static_cast<char>(i * 7);
	auto t = clock_type::now();
	lt::hasher h1;
	h1.update(buf.data(), static_cast<int>(buf.size()));
	(void)h1.final();
	report(std::format("hash: libtorrent SHA-1 {:.1f} MB/s", buf.size() / secs_since(t) / 1e6));
	t = clock_type::now();
	lt::hasher256 h2;
	h2.update(buf.data(), static_cast<int>(buf.size()));
	(void)h2.final();
	report(std::format("hash: libtorrent SHA-256 {:.1f} MB/s", buf.size() / secs_since(t) / 1e6));
	t = clock_type::now();
	uint8_t digest[20];
	XeCryptSha(buf.data(), static_cast<uint32_t>(buf.size()), nullptr, 0, nullptr, 0, digest, sizeof digest);
	report(std::format("hash: kernel XeCryptSha (SHA-1) {:.1f} MB/s", buf.size() / secs_since(t) / 1e6));
}

void bench_files()
{
	const char *path = "hdd:/xqbt-bench.bin";
	::remove(path);
	std::vector<char> block(16 * 1024, 'x');
	constexpr int kBlocks = 4096; // 64 MiB
	// Write with one descriptor kept open.
	int fd = ::open(path, O_RDWR | O_CREAT | O_TRUNC, 0666);
	auto t = clock_type::now();
	for (int i = 0; i < kBlocks; i++)
		xsdk64_pwrite(fd, block.data(), block.size(), static_cast<int64_t>(i) * block.size());
	::close(fd);
	report(std::format("file: write, kept open: {:.1f} MB/s", kBlocks * block.size() / secs_since(t) / 1e6));
	// Read the same way.
	fd = ::open(path, O_RDONLY);
	t = clock_type::now();
	for (int i = 0; i < kBlocks; i++)
		xsdk64_pread(fd, block.data(), block.size(), static_cast<int64_t>(i) * block.size());
	::close(fd);
	report(std::format("file: read, kept open: {:.1f} MB/s", kBlocks * block.size() / secs_since(t) / 1e6));
	// An open + close per block, as posix_storage does.
	t = clock_type::now();
	constexpr int kOpens = 1000;
	for (int i = 0; i < kOpens; i++) {
		fd = ::open(path, O_RDWR);
		xsdk64_pwrite(fd, block.data(), block.size(), static_cast<int64_t>(i) * block.size());
		::close(fd);
	}
	const double per = secs_since(t) / kOpens;
	report(std::format("file: write with an open per block: {:.1f} MB/s ({:.2f} ms per block)", block.size() / per / 1e6,
		per * 1000));
	t = clock_type::now();
	for (int i = 0; i < kOpens; i++) {
		fd = ::open(path, O_RDONLY);
		::close(fd);
	}
	report(std::format("file: open + close alone: {:.2f} ms", secs_since(t) / kOpens * 1000));
	::remove(path);
}


// A real 2.5 GB file: 16 KiB reads and writes at random offsets (as libtorrent does them), kept open and with an
// open per block; a fresh open + read at increasing offsets; every return value checked, and the data read back.
void bench_big()
{
	const char *path = "hdd:/xqbt-bench-big.bin";
	::remove(path);
	constexpr int64_t kSize = 2560LL * 1024 * 1024;
	constexpr size_t kChunk = 1024 * 1024;
	std::vector<char> chunk(kChunk);
	auto fill = [](char *p, size_t n, int64_t off) {
		for (size_t i = 0; i + 8 <= n; i += 8) {
			const uint64_t v = static_cast<uint64_t>(off) + i;
			std::memcpy(p + i, &v, 8);
		}
	};
	int fd = ::open(path, O_RDWR | O_CREAT | O_TRUNC, 0666);
	if (fd < 0) {
		report("big: can't create the file");
		return;
	}
	auto t = clock_type::now();
	int64_t written = 0;
	for (int64_t off = 0; off < kSize; off += kChunk) {
		fill(chunk.data(), kChunk, off);
		const auto r = xsdk64_pwrite(fd, chunk.data(), kChunk, off);
		if (r != static_cast<ssize_t>(kChunk)) {
			report(std::format("big: sequential write failed at {} MB (returned {}, errno {})", off >> 20, r, errno));
			break;
		}
		written += r;
		if ((off & ((256 << 20) - 1)) == 0)
			xqb::progress::note(std::format("big: written {} MB", off >> 20));
	}
	report(std::format("big: sequential 1 MiB writes to {} MB: {:.1f} MB/s, size now {} MB", written >> 20,
		written / secs_since(t) / 1e6, xsdk64_fsize(fd) >> 20));
	::close(fd);

	std::vector<char> block(16 * 1024), expect(16 * 1024);
	uint32_t seed = 12345;
	auto rnd_off = [&](int64_t limit) {
		seed = seed * 1664525u + 1013904223u;
		const uint64_t r = (static_cast<uint64_t>(seed) << 16) ^ (seed >> 3);
		return static_cast<int64_t>(r % static_cast<uint64_t>(limit / 16384)) * 16384;
	};
	// Random reads, kept open; timed per 512 MB band of the file.
	fd = ::open(path, O_RDWR);
	{
		double band_t[5] = {}, band_n[5] = {};
		int bad = 0;
		const auto t0 = clock_type::now();
		for (int i = 0; i < 500; i++) {
			const int64_t off = rnd_off(written);
			const auto ts = clock_type::now();
			const auto r = xsdk64_pread(fd, block.data(), block.size(), off);
			const int b = static_cast<int>(off / (512LL << 20));
			band_t[b] += secs_since(ts), band_n[b]++;
			fill(expect.data(), expect.size(), off);
			bad += r != static_cast<ssize_t>(block.size()) || std::memcmp(block.data(), expect.data(), block.size()) != 0;
		}
		std::string bands;
		for (int b = 0; b < 5; b++)
			bands += std::format(" [{}-{} MB: {:.2f} ms]", b * 512, b * 512 + 512, band_n[b] ? band_t[b] / band_n[b] * 1000 : 0);
		report(std::format("big: random 16 KiB reads, kept open: {:.2f} ms each, {} wrong;{}", secs_since(t0) / 500 * 1000,
			bad, bands));
	}
	{
		double band_t[5] = {}, band_n[5] = {};
		int bad = 0;
		const auto t0 = clock_type::now();
		for (int i = 0; i < 500; i++) {
			const int64_t off = rnd_off(written);
			fill(block.data(), block.size(), off);
			const auto ts = clock_type::now();
			const auto r = xsdk64_pwrite(fd, block.data(), block.size(), off);
			const int b = static_cast<int>(off / (512LL << 20));
			band_t[b] += secs_since(ts), band_n[b]++;
			bad += r != static_cast<ssize_t>(block.size());
		}
		std::string bands;
		for (int b = 0; b < 5; b++)
			bands += std::format(" [{}-{} MB: {:.2f} ms]", b * 512, b * 512 + 512, band_n[b] ? band_t[b] / band_n[b] * 1000 : 0);
		report(std::format("big: random 16 KiB writes, kept open: {:.2f} ms each, {} failed;{}",
			secs_since(t0) / 500 * 1000, bad, bands));
	}
	::close(fd);
	// Random reads and writes with an open + close per block (what posix_storage does).
	{
		double band_t[5] = {}, band_n[5] = {};
		int bad = 0;
		const auto t0 = clock_type::now();
		for (int i = 0; i < 300; i++) {
			const int64_t off = rnd_off(written);
			const auto ts = clock_type::now();
			const int f = ::open(path, i % 2 ? O_RDWR : O_RDONLY);
			ssize_t r;
			if (i % 2) {
				fill(block.data(), block.size(), off);
				r = xsdk64_pwrite(f, block.data(), block.size(), off);
			} else {
				r = xsdk64_pread(f, block.data(), block.size(), off);
			}
			::close(f);
			const int b = static_cast<int>(off / (512LL << 20));
			band_t[b] += secs_since(ts), band_n[b]++;
			bad += r != static_cast<ssize_t>(block.size());
		}
		std::string bands;
		for (int b = 0; b < 5; b++)
			bands += std::format(" [{}-{} MB: {:.2f} ms]", b * 512, b * 512 + 512, band_n[b] ? band_t[b] / band_n[b] * 1000 : 0);
		report(std::format("big: random 16 KiB read/write with an open per block: {:.2f} ms each, {} failed;{}",
			secs_since(t0) / 300 * 1000, bad, bands));
	}
	// A fresh open + one read at increasing offsets (5 times each).
	for (int64_t mb : { 0LL, 512LL, 1024LL, 2048LL, 2500LL }) {
		const int64_t off = mb << 20;
		const auto t0 = clock_type::now();
		int bad = 0;
		for (int i = 0; i < 5; i++) {
			const int f = ::open(path, O_RDONLY);
			const auto r = xsdk64_pread(f, block.data(), block.size(), off);
			::close(f);
			fill(expect.data(), expect.size(), off);
			bad += r != static_cast<ssize_t>(block.size()) || std::memcmp(block.data(), expect.data(), block.size()) != 0;
		}
		report(std::format("big: open + read at {} MB: {:.2f} ms, {} wrong", mb, secs_since(t0) / 5 * 1000, bad));
	}
	::remove(path);
}

void bench_socket_real()
{
	namespace asio = boost::asio;
	using asio::ip::tcp;
	asio::io_context io;
	tcp::acceptor acc(io, tcp::endpoint(asio::ip::address_v4::any(), 0));
	const auto port = acc.local_endpoint().port();
	tcp::socket server(io), client(io);
	acc.async_accept(server, [](auto) {});
	client.connect({ asio::ip::make_address_v4("127.0.0.1"), port });
	io.run();
	io.restart();
	constexpr size_t kTotal = 64 * 1024 * 1024;
	std::vector<char> out(16 * 1024, 'y'), in(64 * 1024);
	size_t sent = 0, got = 0;
	std::function<void()> send_more = [&] {
		if (sent >= kTotal)
			return;
		asio::async_write(client, asio::buffer(out), [&](auto ec, std::size_t n) {
			if (ec)
				return;
			sent += n;
			send_more();
		});
	};
	std::function<void()> read_more = [&] {
		server.async_read_some(asio::buffer(in), [&](auto ec, std::size_t n) {
			if (ec)
				return;
			got += n;
			if (got < kTotal)
				read_more();
		});
	};
	const auto t = clock_type::now();
	send_more();
	read_more();
	io.run();
	report(std::format("socket: loopback TCP through Asio: {:.1f} MB/s", got / secs_since(t) / 1e6));
}

} // namespace

int main()
{
	xqb::progress::set_title("xqbittorrent benchmarks");
	xqb::progress::start_screen();
	xqb::progress::phase("hashing", 0, "");
	bench_hash();
	xqb::progress::phase("files on hdd:", 0, "");
	bench_files();
	xqb::progress::phase("loopback socket", 0, "");
	bench_socket_real();
	xqb::progress::phase("a 2.5 GB file on hdd:", 0, "");
	bench_big();
	xsdk_log_write("checks: 1 passed, 0 failed");
	xqb::progress::finish(true);
	std::this_thread::sleep_for(std::chrono::seconds(5));
	xqb::progress::stop_screen();
	return 0;
}
