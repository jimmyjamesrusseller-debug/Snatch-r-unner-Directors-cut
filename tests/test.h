// Tiny test harness: no dependencies.
#pragma once
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

struct TestCase { const char* name; std::function<void()> fn; };
std::vector<TestCase>& testRegistry();
extern int g_failures;

#define TEST(name) \
    static void name(); \
    static const bool name##_reg = (testRegistry().push_back({#name, name}), true); \
    static void name()

#define CHECK(cond) do { if (!(cond)) { ++g_failures; \
    std::fprintf(stderr, "  %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { auto _a = (a); auto _b = (b); if (!(_a == _b)) { ++g_failures; \
    std::fprintf(stderr, "  %s:%d: CHECK_EQ(%s, %s) failed\n", __FILE__, __LINE__, #a, #b); } } while (0)
