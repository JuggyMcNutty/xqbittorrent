#pragma once

#include <functional>
#include <string>
#include <vector>

namespace xqb::test {

struct Case {
	const char *name;
	std::function<void()> fn;
};

std::vector<Case> &registry();
void fail(const char *file, int line, const std::string &what);

struct Register {
	Register(const char *name, std::function<void()> fn) { registry().push_back({ name, std::move(fn) }); }
};

} // namespace xqb::test

#define XQB_CAT2(a, b) a##b
#define XQB_CAT(a, b) XQB_CAT2(a, b)
#define TEST(name)                                                                                                 \
	static void name();                                                                                            \
	static ::xqb::test::Register XQB_CAT(reg_, name)(#name, name);                                                 \
	static void name()
#define CHECK(cond)                                                                                                \
	do {                                                                                                           \
		if (!(cond))                                                                                               \
			::xqb::test::fail(__FILE__, __LINE__, #cond);                                                          \
	} while (0)
#define CHECK_EQ(a, b) CHECK((a) == (b))
