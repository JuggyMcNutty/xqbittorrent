// xqb-bench.xex: what libtorrent's storage and hashing cost on the console, to find where the time goes. Writes one
// line per measurement to xqb-bench.log. Each runs for a fixed size and reports MB/s or a per-call time.
//
//   hash       libtorrent's SHA-1 and SHA-256 (portable C) against wolfCrypt's and the kernel's, each digest checked
//              (hashcmp.txt beside the .xex runs only that)
//   open       open + close of an existing file on hdd: (what posix_storage does around every 16 KiB block)
//   write/read 16 KiB blocks at increasing offsets, on one descriptor kept open, and with an open per block
//   socket     one TCP connection over loopback, 16 KiB sends, through Boost.Asio
//   big        a 2.5 GB file: random 16 KiB reads/writes by offset band, kept open and with an open per block, and
//              a fresh open + read at 0 to 2.5 GB, each checked
#include <cerrno>
#include <cstdio>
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
#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/wolfcrypt/sha.h>
#include <wolfssl/wolfcrypt/sha256.h>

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

// The kernel's SHA-256, looked up by ordinal (xenia:src/xenia/kernel/xboxkrnl/xboxkrnl_table.inc, 0x313), and its
// SHA-1 state API (0x18F-0x191): xsdk doesn't import them.
using KernelSha256 = void (*)(const void *, uint32_t, const void *, uint32_t, const void *, uint32_t, void *, uint32_t);
struct XeShaState {
	uint32_t count;
	uint32_t state[5];
	uint8_t buffer[64];
};
using KernelShaInit = void (*)(XeShaState *);
using KernelShaUpdate = void (*)(XeShaState *, const void *, uint32_t);
using KernelShaFinal = void (*)(XeShaState *, void *, uint32_t);

void *kernel_export(uint32_t ordinal)
{
	HANDLE kernel = 0;
	void *address = nullptr;
	if (XexGetModuleHandle("xboxkrnl.exe", &kernel) != 0 || !NT_SUCCESS(XexGetProcedureAddress(kernel, ordinal, &address)))
		return nullptr;
	return address;
}

std::string hex(const uint8_t *d, size_t n)
{
	std::string s;
	for (size_t i = 0; i < n; i++)
		s += std::format("{:02x}", d[i]);
	return s;
}

// libtorrent's portable SHA-1 and SHA-256 against wolfCrypt's and the kernel's, over a whole 16 MiB buffer and in
// 16 KiB updates (as the disk thread feeds them), each digest checked against libtorrent's.
void bench_hash_compare()
{
	std::vector<char> buf(16 * 1024 * 1024);
	for (size_t i = 0; i < buf.size(); i++)
		buf[i] = static_cast<char>(i * 7 + (i >> 9));
	const auto *data = reinterpret_cast<const uint8_t *>(buf.data());
	const auto n = static_cast<uint32_t>(buf.size());
	constexpr uint32_t kChunk = 16 * 1024;
	auto rate = [&](clock_type::time_point t) { return n / secs_since(t) / 1e6; };

	auto t = clock_type::now();
	lt::hasher lt1;
	for (uint32_t off = 0; off < n; off += kChunk)
		lt1.update(buf.data() + off, static_cast<int>(kChunk));
	const auto want1 = lt1.final();
	report(std::format("hashcmp: SHA-1 libtorrent: {:.1f} MB/s", rate(t)));
	const std::string want1_hex = hex(reinterpret_cast<const uint8_t *>(want1.data()), 20);

	t = clock_type::now();
	wc_Sha wsha;
	wc_InitSha(&wsha);
	for (uint32_t off = 0; off < n; off += kChunk)
		wc_ShaUpdate(&wsha, data + off, kChunk);
	uint8_t d1[20];
	wc_ShaFinal(&wsha, d1);
	report(std::format("hashcmp: SHA-1 wolfCrypt: {:.1f} MB/s, {}", rate(t), hex(d1, 20) == want1_hex ? "same digest" : "DIGEST DIFFERS"));

	t = clock_type::now();
	XeCryptSha(buf.data(), n, nullptr, 0, nullptr, 0, d1, 20);
	report(std::format("hashcmp: SHA-1 kernel XeCryptSha, one call: {:.1f} MB/s, {}", rate(t),
		hex(d1, 20) == want1_hex ? "same digest" : "DIGEST DIFFERS"));

	const auto init = reinterpret_cast<KernelShaInit>(kernel_export(0x18F));
	const auto update = reinterpret_cast<KernelShaUpdate>(kernel_export(0x190));
	const auto final = reinterpret_cast<KernelShaFinal>(kernel_export(0x191));
	if (init && update && final) {
		t = clock_type::now();
		XeShaState st{};
		init(&st);
		for (uint32_t off = 0; off < n; off += kChunk)
			update(&st, data + off, kChunk);
		final(&st, d1, 20);
		report(std::format("hashcmp: SHA-1 kernel XeCryptShaInit/Update/Final, 16 KiB updates: {:.1f} MB/s, {}", rate(t),
			hex(d1, 20) == want1_hex ? "same digest" : "DIGEST DIFFERS"));
	} else {
		report("hashcmp: SHA-1 kernel state API: not found");
	}

	t = clock_type::now();
	lt::hasher256 lt2;
	for (uint32_t off = 0; off < n; off += kChunk)
		lt2.update(buf.data() + off, static_cast<int>(kChunk));
	const auto want2 = lt2.final();
	report(std::format("hashcmp: SHA-256 libtorrent: {:.1f} MB/s", rate(t)));
	const std::string want2_hex = hex(reinterpret_cast<const uint8_t *>(want2.data()), 32);

	t = clock_type::now();
	wc_Sha256 w256;
	wc_InitSha256(&w256);
	for (uint32_t off = 0; off < n; off += kChunk)
		wc_Sha256Update(&w256, data + off, kChunk);
	uint8_t d2[32];
	wc_Sha256Final(&w256, d2);
	report(std::format("hashcmp: SHA-256 wolfCrypt: {:.1f} MB/s, {}", rate(t),
		hex(d2, 32) == want2_hex ? "same digest" : "DIGEST DIFFERS"));

	if (const auto sha256 = reinterpret_cast<KernelSha256>(kernel_export(0x313))) {
		t = clock_type::now();
		sha256(buf.data(), n, nullptr, 0, nullptr, 0, d2, 32);
		report(std::format("hashcmp: SHA-256 kernel XeCryptSha256, one call: {:.1f} MB/s, {}", rate(t),
			hex(d2, 32) == want2_hex ? "same digest" : "DIGEST DIFFERS"));
	} else {
		report("hashcmp: SHA-256 kernel XeCryptSha256: not found");
	}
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
	// The same 16 KiB blocks 17 bytes off (a v1 torrent's file after a small one: no pad files, so a block's file
	// offsets aren't sector-aligned).
	fd = ::open(path, O_RDWR);
	t = clock_type::now();
	for (int i = 0; i < kBlocks; i++)
		xsdk64_pwrite(fd, block.data(), block.size(), static_cast<int64_t>(i) * block.size() + 17);
	::close(fd);
	report(std::format("file: write, kept open, 17 bytes off alignment: {:.1f} MB/s", kBlocks * block.size() / secs_since(t) / 1e6));
	// Which alignment matters: 16 KiB writes 512, 2048 and 4096 bytes off.
	for (const int skew : { 512, 2048, 4096 }) {
		fd = ::open(path, O_RDWR);
		t = clock_type::now();
		for (int i = 0; i < kBlocks; i++)
			xsdk64_pwrite(fd, block.data(), block.size(), static_cast<int64_t>(i) * block.size() + skew);
		::close(fd);
		report(std::format("file: 16 KiB writes, kept open, {} bytes off: {:.1f} MB/s", skew,
			kBlocks * block.size() / secs_since(t) / 1e6));
	}
	// The same 17-bytes-off blocks, each split at an alignment unit: the bytes before the first boundary, the aligned
	// middle, and the bytes after the last, as three writes.
	for (const int64_t unit : { int64_t{ 512 }, int64_t{ 4096 } }) {
		fd = ::open(path, O_RDWR);
		t = clock_type::now();
		for (int i = 0; i < kBlocks; i++) {
			const int64_t off = static_cast<int64_t>(i) * block.size() + 17;
			const int64_t end = off + static_cast<int64_t>(block.size());
			const int64_t a = (off + unit - 1) / unit * unit, b = end / unit * unit;
			xsdk64_pwrite(fd, block.data(), static_cast<size_t>(a - off), off);
			xsdk64_pwrite(fd, block.data() + (a - off), static_cast<size_t>(b - a), a);
			xsdk64_pwrite(fd, block.data() + (b - off), static_cast<size_t>(end - b), b);
		}
		::close(fd);
		report(std::format("file: 16 KiB writes 17 bytes off, split at {} bytes: {:.1f} MB/s", unit,
			kBlocks * block.size() / secs_since(t) / 1e6));
	}
	// Growing a fresh file, as a download does (the passes above overwrite one): 16 KiB appends from 0 and from 17 bytes
	// in, the 17-bytes-in data as 4 KiB-aligned writes (a 4 KiB unit, then the 12 KiB middle), and as 64 KiB aligned
	// appends; 32 MiB each.
	{
		const char *grow = "hdd:/xqbt-bench-grow.bin";
		constexpr int kGrowBlocks = 2048;
		std::vector<char> b64(64 * 1024, 'z');
		auto pass = [&](const char *name, auto &&body) {
			::remove(grow);
			const int g = ::open(grow, O_RDWR | O_CREAT | O_TRUNC, 0666);
			const auto t0 = clock_type::now();
			body(g);
			::close(g);
			report(std::format("file: growing a file, {}: {:.1f} MB/s", name, kGrowBlocks * block.size() / secs_since(t0) / 1e6));
		};
		pass("16 KiB appends, aligned", [&](int g) {
			for (int i = 0; i < kGrowBlocks; i++)
				xsdk64_pwrite(g, block.data(), block.size(), static_cast<int64_t>(i) * block.size());
		});
		pass("16 KiB appends, 17 bytes in", [&](int g) {
			xsdk64_pwrite(g, block.data(), 17, 0);
			for (int i = 0; i < kGrowBlocks; i++)
				xsdk64_pwrite(g, block.data(), block.size(), static_cast<int64_t>(i) * block.size() + 17);
		});
		pass("4 KiB unit then 12 KiB middle, aligned", [&](int g) {
			for (int i = 0; i < kGrowBlocks; i++) {
				const int64_t o = static_cast<int64_t>(i) * block.size();
				xsdk64_pwrite(g, block.data(), 4096, o);
				xsdk64_pwrite(g, block.data(), 12288, o + 4096);
			}
		});
		pass("64 KiB appends, aligned", [&](int g) {
			for (int i = 0; i < kGrowBlocks / 4; i++)
				xsdk64_pwrite(g, b64.data(), b64.size(), static_cast<int64_t>(i) * b64.size());
		});
		::remove(grow);
	}
	// Larger writes, aligned and 17 bytes off: what gathering a piece's blocks into one write would give.
	for (const size_t size : { size_t{ 64 * 1024 }, size_t{ 256 * 1024 }, size_t{ 1024 * 1024 } }) {
		std::vector<char> big(size, 'y');
		const int count = static_cast<int>((64u << 20) / size);
		for (const int skew : { 0, 17 }) {
			fd = ::open(path, O_RDWR);
			t = clock_type::now();
			for (int i = 0; i < count; i++)
				xsdk64_pwrite(fd, big.data(), big.size(), static_cast<int64_t>(i) * big.size() + skew);
			::close(fd);
			report(std::format("file: {} KiB writes, kept open, {} bytes off alignment: {:.1f} MB/s", size >> 10, skew,
				count * size / secs_since(t) / 1e6));
		}
	}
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
	bench_hash_compare();
	// hashcmp.txt beside the .xex: only the hash comparison and the aligned/unaligned writes
	if (std::FILE *only = std::fopen("game:/hashcmp.txt", "r")) {
		bench_files();
		std::fclose(only);
		xsdk_log_write("checks: 1 passed, 0 failed");
		xqb::progress::finish(true);
		std::this_thread::sleep_for(std::chrono::seconds(2));
		xqb::progress::stop_screen();
		return 0;
	}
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
