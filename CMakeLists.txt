# xqbittorrent: one project, two builds.
#   Host (Linux):  cmake -S . -B build-host -G Ninja && cmake --build build-host && ctest --test-dir build-host
#   Console:       cmake -S . -B build-xsdk -G Ninja -DCMAKE_TOOLCHAIN_FILE=third_party/xsdk/cmake/xsdk.cmake
# The xsdk toolchain file sets XSDK; code tells the targets apart by __XSDK__.
cmake_minimum_required(VERSION 3.25)
project(xqbittorrent VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_C_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(XQB_TITLE_ID 0x58514254 CACHE STRING "The .xex title ID (\"XQBT\")")
set(XQB_WARNINGS -Wall -Wextra -Werror)

configure_file(src/core/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/xqb/version.h" @ONLY)

# The hello title (Phase 0): splash, a cleared screen, Back to quit. Checks the toolchain and the .xex packaging.
if(XSDK)
	add_executable(xqb-hello tests/console/hello.c)
	target_compile_options(xqb-hello PRIVATE ${XQB_WARNINGS})
	xsdk_add_xex(xqb-hello TITLE_ID 0x58514248 NAME "xqbittorrent hello" VERSION ${PROJECT_VERSION}.0)
endif()

include(cmake/boost.cmake)
include(cmake/wolfssl.cmake)
include(cmake/libtorrent.cmake)

# pugixml (third_party/pugixml, v1.16): RSS and Atom parsing.
add_library(xqb_pugixml STATIC third_party/pugixml/src/pugixml.cpp)
target_include_directories(xqb_pugixml SYSTEM PUBLIC third_party/pugixml/src)
target_compile_options(xqb_pugixml PRIVATE -w)

# Dear ImGui (third_party/imgui: imgui-xenon, upstream ImGui with an xsdk backend) and Nayuki's QR code generator,
# for the console UI. The UI is portable; the host renders it in software for screenshot tests (tools/ui_shots.cpp).
set(XQB_IMGUI third_party/imgui)
add_library(xqb_imgui STATIC ${XQB_IMGUI}/imgui.cpp ${XQB_IMGUI}/imgui_draw.cpp ${XQB_IMGUI}/imgui_tables.cpp
	${XQB_IMGUI}/imgui_widgets.cpp third_party/qrcodegen/cpp/qrcodegen.cpp)
target_include_directories(xqb_imgui SYSTEM PUBLIC ${XQB_IMGUI} ${XQB_IMGUI}/backends third_party/qrcodegen/cpp)
target_compile_definitions(xqb_imgui PUBLIC IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
target_compile_options(xqb_imgui PRIVATE -w)
if(XSDK)
	target_sources(xqb_imgui PRIVATE ${XQB_IMGUI}/backends/imgui_impl_xsdk.cpp)
endif()

# The portable core: no xsdk calls, builds on the host and the console alike.
add_library(xqb_core STATIC
	src/api/http_server.cpp
	src/api/webui.cpp
	src/core/creator.cpp
	src/core/engine_settings.cpp
	src/core/fs_rules.cpp
	src/core/preferences.cpp
	src/core/rss.cpp
	src/core/session.cpp
	src/core/sha256.cpp
	src/core/version.cpp
	src/net/http_client.cpp
	src/net/identity.cpp
	src/net/tcp.cpp
	src/net/tls.cpp
	src/platform/log_ring.cpp
	src/platform/progress.cpp
	src/ui/console_ui.cpp
	src/ui/view.cpp
)
target_include_directories(xqb_core PUBLIC src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(xqb_core SYSTEM PUBLIC third_party/include)
target_compile_options(xqb_core PRIVATE ${XQB_WARNINGS})
target_compile_definitions(xqb_core PRIVATE XQB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(xqb_core PUBLIC xqb_libtorrent xqb_wolfssl xqb_pugixml xqb_imgui)

if(XSDK)
	add_library(xqb_platform STATIC src/platform/xsdk/platform.cpp src/platform/xsdk/console.cpp
		src/platform/xsdk/addresses.cpp src/platform/xsdk/progress_screen.cpp src/platform/xsdk/volume.cpp)
else()
	add_library(xqb_platform STATIC src/platform/posix/platform.cpp src/platform/posix/addresses.cpp)
	target_compile_definitions(xqb_platform PRIVATE XQB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
endif()
target_link_libraries(xqb_platform PUBLIC xqb_core)
target_compile_options(xqb_platform PRIVATE ${XQB_WARNINGS})

# The engine checks shared by the host unit tests and the console test title (tests/checks).
add_library(xqb_checks STATIC tests/checks/asio_check.cpp tests/checks/lt_check.cpp tests/checks/tls_check.cpp)
target_link_libraries(xqb_checks PUBLIC xqb_libtorrent xqb_boost_asio xqb_platform xqb_core xqb_platform)
target_compile_options(xqb_checks PRIVATE ${XQB_WARNINGS})

if(XSDK)
	# The title.
	add_executable(xqbittorrent src/main_xsdk.cpp src/app.cpp)
	target_link_libraries(xqbittorrent PRIVATE xqb_platform xqb_core xqb_platform)
	target_compile_options(xqbittorrent PRIVATE ${XQB_WARNINGS})
	xsdk_add_xex(xqbittorrent TITLE_ID ${XQB_TITLE_ID} NAME "xqbittorrent" VERSION ${PROJECT_VERSION}.0)

	add_executable(xqb-soak tests/console/soak_main.cpp tools/soak.cpp)
	target_compile_definitions(xqb-soak PRIVATE XQB_SOAK_NO_MAIN)
	target_link_libraries(xqb-soak PRIVATE xqb_platform xqb_core xqb_platform)
	xsdk_add_xex(xqb-soak TITLE_ID 0x58514256 NAME "xqbittorrent soak" VERSION ${PROJECT_VERSION}.0)

	add_executable(xqb-bench tests/console/bench.cpp)
	target_link_libraries(xqb-bench PRIVATE xqb_platform xqb_core xqb_platform)
	xsdk_add_xex(xqb-bench TITLE_ID 0x58514257 NAME "xqbittorrent bench" VERSION ${PROJECT_VERSION}.0)

	add_executable(xqb-console-test tests/console/console_test.cpp)
	target_link_libraries(xqb-console-test PRIVATE xqb_checks xqb_wolfcrypt_test xqb_platform xqb_core xqb_platform)
	target_compile_options(xqb-console-test PRIVATE ${XQB_WARNINGS})
	xsdk_add_xex(xqb-console-test TITLE_ID 0x58514255 NAME "xqbittorrent tests" VERSION ${PROJECT_VERSION}.0)
endif()

if(NOT XSDK)
	# The headless app with the WebUI (like qbittorrent-nox).
	add_executable(xqbittorrent src/main_host.cpp src/app.cpp)
	target_link_libraries(xqbittorrent PRIVATE xqb_platform xqb_core xqb_platform)
	target_compile_options(xqbittorrent PRIVATE ${XQB_WARNINGS})

	# The console UI rendered in software and driven by a simulated gamepad (screenshots + navigation checks).
	find_package(ZLIB REQUIRED)
	add_executable(xqb-ui-shots tools/ui_shots.cpp src/app.cpp)
	target_link_libraries(xqb-ui-shots PRIVATE xqb_platform xqb_core xqb_platform ZLIB::ZLIB)
	target_compile_definitions(xqb-ui-shots PRIVATE XQB_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

	# Soak: many torrents over loopback with memory watched, and a restart from BT_backup.
	add_executable(xqb-soak tools/soak.cpp)
	target_link_libraries(xqb-soak PRIVATE xqb_platform xqb_core xqb_platform)

	# Host tools: the Session as a command-line peer, for interop tests (tests/interop).
	add_executable(xqb-peer tools/xqb_peer.cpp)
	target_link_libraries(xqb-peer PRIVATE xqb_platform xqb_core xqb_platform)
	target_compile_options(xqb-peer PRIVATE ${XQB_WARNINGS})

	include(CTest)
	if(BUILD_TESTING)
		add_subdirectory(tests/unit)
	endif()
endif()
