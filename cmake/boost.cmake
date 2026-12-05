# Boost (third_party/boost: boost-xenon, Boost 1.90's headers with Boost.Asio ported to xsdk). Header-only; Asio's
# implementation is compiled once, in xqb_boost_asio (BOOST_ASIO_SEPARATE_COMPILATION).
add_library(xqb_boost INTERFACE)
target_include_directories(xqb_boost SYSTEM INTERFACE "${CMAKE_SOURCE_DIR}/third_party/boost")
target_compile_definitions(xqb_boost INTERFACE BOOST_ASIO_NO_DEPRECATED BOOST_ASIO_SEPARATE_COMPILATION
	BOOST_ASIO_DISABLE_BOOST_COROUTINE)

# The POSIX names and calls xsdk hasn't got that Asio and libtorrent use (src/compat). Its headers go before xsdk's.
add_library(xqb_compat INTERFACE)
if(XSDK)
	add_library(xqb_compat_impl STATIC "${CMAKE_SOURCE_DIR}/src/compat/socket_extra.c" "${CMAKE_SOURCE_DIR}/src/compat/inet.c")
	target_include_directories(xqb_compat_impl SYSTEM BEFORE PUBLIC "${CMAKE_SOURCE_DIR}/src/compat/include")
	target_compile_options(xqb_compat_impl PRIVATE -Wall -Wextra -Werror)
	target_link_libraries(xqb_compat INTERFACE xqb_compat_impl)
endif()
target_link_libraries(xqb_boost INTERFACE xqb_compat)

add_library(xqb_boost_asio STATIC "${CMAKE_SOURCE_DIR}/src/compat/asio_impl.cpp")
target_link_libraries(xqb_boost_asio PUBLIC xqb_boost)
if(NOT XSDK)
	find_package(Threads REQUIRED)
	target_link_libraries(xqb_boost_asio PUBLIC Threads::Threads)
endif()
