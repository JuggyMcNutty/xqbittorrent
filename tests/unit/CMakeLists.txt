# Host unit tests: a minimal self-contained runner, so tests need no third-party framework.
add_executable(xqb_unit_tests main.cpp test_version.cpp test_asio.cpp)
target_link_libraries(xqb_unit_tests PRIVATE xqb_checks xqb_platform xqb_core xqb_platform)
target_compile_options(xqb_unit_tests PRIVATE ${XQB_WARNINGS})
add_test(NAME unit COMMAND xqb_unit_tests)

# The same Asio check on the console's reactor (poll-backed select reactor, loopback interrupter), built for Linux.
add_library(xqb_boost_asio_xsdk_reactor STATIC ${CMAKE_SOURCE_DIR}/src/compat/asio_impl.cpp
	${CMAKE_SOURCE_DIR}/tests/checks/asio_check.cpp)
target_link_libraries(xqb_boost_asio_xsdk_reactor PUBLIC xqb_boost Threads::Threads)
target_compile_definitions(xqb_boost_asio_xsdk_reactor PUBLIC BOOST_ASIO_XSDK_REACTOR_ON_HOST)
add_executable(xqb_unit_tests_xsdk_reactor main.cpp test_asio.cpp)
target_link_libraries(xqb_unit_tests_xsdk_reactor PRIVATE xqb_boost_asio_xsdk_reactor)
add_test(NAME asio_xsdk_reactor COMMAND xqb_unit_tests_xsdk_reactor)
