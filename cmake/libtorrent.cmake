# libtorrent-rasterbar 2.0 (third_party/libtorrent: libtorrent-xenon, ported to xsdk), built from its sources with our
# own settings for the host and the console. Upstream's CMake is skipped: its probes look for OpenSSL and Boost
# installs, neither of which the console has.
#
# Stage 1 (now): no TLS (no HTTPS trackers, no SSL torrents); libtorrent's own SHA-1/SHA-256; mmap off on the console,
# so the posix disk I/O back end (fopen/fread/fwrite, 64-bit seeks) does the storage.
set(XQB_LT_DIR "${CMAKE_SOURCE_DIR}/third_party/libtorrent")

file(GLOB xqb_lt_sources "${XQB_LT_DIR}/src/*.cpp")
file(GLOB xqb_lt_kademlia "${XQB_LT_DIR}/src/kademlia/*.cpp")
file(GLOB xqb_lt_ed25519 "${XQB_LT_DIR}/src/ed25519/*.cpp")
if(XSDK)
	# No file mappings on the console: the posix disk I/O back end does the storage.
	list(FILTER xqb_lt_sources EXCLUDE REGEX "/(mmap|mmap_disk_io|mmap_storage|file_view_pool)\\.cpp$")
endif()

add_library(xqb_libtorrent STATIC ${xqb_lt_sources} ${xqb_lt_kademlia} ${xqb_lt_ed25519})
target_include_directories(xqb_libtorrent SYSTEM PUBLIC "${XQB_LT_DIR}/include")
target_include_directories(xqb_libtorrent PRIVATE "${XQB_LT_DIR}/deps/try_signal" "${XQB_LT_DIR}/src")
target_link_libraries(xqb_libtorrent PUBLIC xqb_boost_asio)
target_compile_definitions(xqb_libtorrent PUBLIC
	TORRENT_NO_DEPRECATE
	TORRENT_USE_I2P=0
	BOOST_ASIO_ENABLE_CANCELIO
	BOOST_ASIO_HAS_STD_CHRONO
	PRIVATE TORRENT_BUILDING_LIBRARY)
target_compile_options(xqb_libtorrent PRIVATE -w)
if(XSDK)
	# The console: no IPv6, no mmap of files, posix disk I/O, no try_signal (no signals to catch).
	# The platform settings are libtorrent-xenon's config.hpp, under __XSDK__; the 64-bit file calls are src/compat's.
	target_link_libraries(xqb_libtorrent PUBLIC xqb_compat)
	target_sources(xqb_libtorrent PRIVATE "${XQB_LT_DIR}/src/xsdk_file64.c")
else()
	target_sources(xqb_libtorrent PRIVATE "${XQB_LT_DIR}/deps/try_signal/try_signal.cpp"
		"${XQB_LT_DIR}/deps/try_signal/signal_error_code.cpp")
endif()
