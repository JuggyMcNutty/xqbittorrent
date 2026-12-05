# wolfSSL from third_party/wolfssl (pinned upstream tag), built with our own settings header
# (third_party/wolfssl-config/user_settings.h) for both the host and the console. Upstream's CMake is skipped: its
# probes don't suit the console, and WOLFSSL_USER_SETTINGS replaces all of its options anyway.
set(XQB_WOLFSSL_DIR "${CMAKE_SOURCE_DIR}/third_party/wolfssl")
set(XQB_WOLFSSL_CONFIG "${CMAKE_SOURCE_DIR}/third_party/wolfssl-config")

file(GLOB xqb_wolfcrypt_sources "${XQB_WOLFSSL_DIR}/wolfcrypt/src/*.c")
# misc.c is included by the other sources; evp.c by ssl.c; the rest are FIPS or async builds.
list(FILTER xqb_wolfcrypt_sources EXCLUDE REGEX
	"/(evp|evp_pk|misc|selftest|fips|fips_test|wolfcrypt_first|wolfcrypt_last|async)\\.c$")
file(GLOB xqb_wolfssl_sources "${XQB_WOLFSSL_DIR}/src/*.c")
# These are #included by ssl.c.
list(FILTER xqb_wolfssl_sources EXCLUDE REGEX
	"/(bio|conf|pk|pk_ec|pk_rsa|sniffer|x509|x509_str|ssl_[a-z0-9_]+)\\.c$")

add_library(xqb_wolfssl STATIC ${xqb_wolfcrypt_sources} ${xqb_wolfssl_sources})
target_include_directories(xqb_wolfssl SYSTEM PUBLIC "${XQB_WOLFSSL_DIR}" "${XQB_WOLFSSL_CONFIG}")
target_compile_definitions(xqb_wolfssl PUBLIC WOLFSSL_USER_SETTINGS)
if(XSDK)
	target_sources(xqb_wolfssl PRIVATE "${XQB_WOLFSSL_CONFIG}/seed_xsdk.c")
	# The OpenSSL layer names IPv6 types even where they go unused; src/compat has them.
	target_link_libraries(xqb_wolfssl PUBLIC xqb_compat)
	# The console's newlib is strict about some of wolfSSL's casts; keep warnings visible but not fatal here.
	target_compile_options(xqb_wolfssl PRIVATE -w)
else()
	target_compile_options(xqb_wolfssl PRIVATE -w)
	target_link_libraries(xqb_wolfssl PUBLIC m)
endif()

# wolfCrypt's own test suite, as a host program and, on the console, as a title.
add_library(xqb_wolfcrypt_test OBJECT "${XQB_WOLFSSL_DIR}/wolfcrypt/test/test.c")
target_link_libraries(xqb_wolfcrypt_test PUBLIC xqb_wolfssl)
target_compile_definitions(xqb_wolfcrypt_test PRIVATE NO_MAIN_DRIVER)
target_compile_options(xqb_wolfcrypt_test PRIVATE -w)
if(XSDK)
	# xsdk's GCC defines __unix__, which turns on the RNG lock tests that need pipe(); the console has none.
	target_compile_options(xqb_wolfcrypt_test PRIVATE -U__unix__ -U__unix)
	# The suite's keys and certificates built in, not read from ./certs (which isn't beside the .xex).
	target_compile_definitions(xqb_wolfcrypt_test PRIVATE NO_FILESYSTEM USE_CERT_BUFFERS_2048 USE_CERT_BUFFERS_256
		USE_CERT_BUFFERS_25519)
endif()
