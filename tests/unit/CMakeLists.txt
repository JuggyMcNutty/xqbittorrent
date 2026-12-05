# Host unit tests: a minimal self-contained runner, so tests need no third-party framework.
add_executable(xqb_unit_tests main.cpp test_version.cpp test_asio.cpp test_libtorrent.cpp test_tls.cpp
	test_fs_rules.cpp test_session.cpp test_rss.cpp
	test_inet.cpp ${CMAKE_SOURCE_DIR}/src/compat/inet.c)
target_link_libraries(xqb_unit_tests PRIVATE xqb_checks xqb_platform xqb_core xqb_platform)
target_compile_options(xqb_unit_tests PRIVATE ${XQB_WARNINGS})
add_test(NAME unit COMMAND xqb_unit_tests)

# The same Asio check on the console's reactor (poll-backed select reactor, loopback interrupter), built for Linux.
add_library(xqb_boost_asio_xsdk_reactor STATIC ${CMAKE_SOURCE_DIR}/src/compat/asio_impl.cpp
	${CMAKE_SOURCE_DIR}/tests/checks/asio_check.cpp)
target_link_libraries(xqb_boost_asio_xsdk_reactor PUBLIC xqb_boost Threads::Threads)
# A small poll chunk, so the console reactor's chunked waits (XAM's select takes 64 sockets) run hard here.
target_compile_definitions(xqb_boost_asio_xsdk_reactor PUBLIC BOOST_ASIO_XSDK_REACTOR_ON_HOST BOOST_ASIO_XSDK_POLL_MAX=8)
add_executable(xqb_unit_tests_xsdk_reactor main.cpp test_asio.cpp)
target_link_libraries(xqb_unit_tests_xsdk_reactor PRIVATE xqb_boost_asio_xsdk_reactor)
add_test(NAME asio_xsdk_reactor COMMAND xqb_unit_tests_xsdk_reactor)

# libtorrent on the console's reactor too (its own copy of libtorrent, built with BOOST_ASIO_XSDK_REACTOR_ON_HOST).
add_library(xqb_libtorrent_xsdk_reactor STATIC $<TARGET_PROPERTY:xqb_libtorrent,SOURCES>
	${CMAKE_SOURCE_DIR}/tests/checks/lt_check.cpp)
target_include_directories(xqb_libtorrent_xsdk_reactor SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/third_party/libtorrent/include)
target_include_directories(xqb_libtorrent_xsdk_reactor PRIVATE ${CMAKE_SOURCE_DIR}/third_party/libtorrent/deps/try_signal
	${CMAKE_SOURCE_DIR}/third_party/libtorrent/src ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(xqb_libtorrent_xsdk_reactor PUBLIC $<TARGET_PROPERTY:xqb_libtorrent,INTERFACE_COMPILE_DEFINITIONS>
	PRIVATE TORRENT_BUILDING_LIBRARY)
target_compile_options(xqb_libtorrent_xsdk_reactor PRIVATE -w)
target_link_libraries(xqb_libtorrent_xsdk_reactor PUBLIC xqb_boost_asio_xsdk_reactor xqb_wolfssl)
target_include_directories(xqb_libtorrent_xsdk_reactor SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/third_party/wolfssl/wolfssl)
target_sources(xqb_unit_tests_xsdk_reactor PRIVATE test_libtorrent.cpp)
target_link_libraries(xqb_unit_tests_xsdk_reactor PRIVATE xqb_libtorrent_xsdk_reactor)
# engine_settings and platform::memory, built against this copy of libtorrent
target_sources(xqb_unit_tests_xsdk_reactor PRIVATE ${CMAKE_SOURCE_DIR}/src/core/engine_settings.cpp
	${CMAKE_SOURCE_DIR}/src/core/version.cpp ${CMAKE_SOURCE_DIR}/src/platform/posix/platform.cpp
	${CMAKE_SOURCE_DIR}/src/platform/log_ring.cpp)
target_include_directories(xqb_unit_tests_xsdk_reactor PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(xqb_unit_tests_xsdk_reactor PRIVATE XQB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# posix_storage on the console's cached-descriptor files (TORRENT_FD_FILE_POINTER), on the host: the Session tests and
# the loopback transfer run against it.
add_library(xqb_libtorrent_fd STATIC $<TARGET_PROPERTY:xqb_libtorrent,SOURCES>)
target_include_directories(xqb_libtorrent_fd SYSTEM PUBLIC ${CMAKE_SOURCE_DIR}/third_party/libtorrent/include
	${CMAKE_SOURCE_DIR}/third_party/wolfssl/wolfssl)
target_include_directories(xqb_libtorrent_fd PRIVATE ${CMAKE_SOURCE_DIR}/third_party/libtorrent/deps/try_signal
	${CMAKE_SOURCE_DIR}/third_party/libtorrent/src)
target_compile_definitions(xqb_libtorrent_fd PUBLIC $<TARGET_PROPERTY:xqb_libtorrent,INTERFACE_COMPILE_DEFINITIONS>
	TORRENT_FD_FILE_POINTER=1 PRIVATE TORRENT_BUILDING_LIBRARY)
target_compile_options(xqb_libtorrent_fd PRIVATE -w)
target_link_libraries(xqb_libtorrent_fd PUBLIC xqb_boost_asio xqb_wolfssl)
add_executable(xqb_unit_tests_fd main.cpp test_libtorrent.cpp test_session.cpp ${CMAKE_SOURCE_DIR}/tests/checks/lt_check.cpp
	${CMAKE_SOURCE_DIR}/src/core/session.cpp ${CMAKE_SOURCE_DIR}/src/core/preferences.cpp ${CMAKE_SOURCE_DIR}/src/core/fs_rules.cpp
	${CMAKE_SOURCE_DIR}/src/core/engine_settings.cpp ${CMAKE_SOURCE_DIR}/src/core/version.cpp
	${CMAKE_SOURCE_DIR}/src/net/http_client.cpp ${CMAKE_SOURCE_DIR}/src/net/tcp.cpp ${CMAKE_SOURCE_DIR}/src/net/tls.cpp
	${CMAKE_SOURCE_DIR}/src/platform/posix/platform.cpp ${CMAKE_SOURCE_DIR}/src/platform/log_ring.cpp)
target_include_directories(xqb_unit_tests_fd PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_BINARY_DIR}/generated)
target_include_directories(xqb_unit_tests_fd SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party/include)
target_compile_definitions(xqb_unit_tests_fd PRIVATE XQB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(xqb_unit_tests_fd PRIVATE xqb_libtorrent_fd)
add_test(NAME fd_file_pointer COMMAND xqb_unit_tests_fd)
