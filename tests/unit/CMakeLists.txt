# Host unit tests: a minimal self-contained runner, so tests need no third-party framework.
add_executable(xqb_unit_tests main.cpp test_version.cpp)
target_link_libraries(xqb_unit_tests PRIVATE xqb_platform xqb_core xqb_platform)
target_compile_options(xqb_unit_tests PRIVATE ${XQB_WARNINGS})
add_test(NAME unit COMMAND xqb_unit_tests)
