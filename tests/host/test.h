#pragma once
// Minimal test harness: TEST(name) { CHECK(...); }  — no external dependencies.
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

struct TestCase {
  const char* name;
  std::function<void()> fn;
};
std::vector<TestCase>& testRegistry();
extern int g_checks, g_failures;
extern const char* g_current;

struct TestRegistrar {
  TestRegistrar(const char* n, std::function<void()> f) { testRegistry().push_back({n, std::move(f)}); }
};

#define TEST(name)                                         \
  static void name();                                      \
  static TestRegistrar reg_##name(#name, name);            \
  static void name()

#define CHECK(cond)                                                                  \
  do {                                                                               \
    ++g_checks;                                                                      \
    if (!(cond)) {                                                                   \
      ++g_failures;                                                                  \
      std::printf("  FAIL %s:%d [%s] %s\n", __FILE__, __LINE__, g_current, #cond);   \
    }                                                                                \
  } while (0)

#define CHECK_EQ(a, b)                                                                          \
  do {                                                                                          \
    ++g_checks;                                                                                 \
    auto va_ = (a);                                                                             \
    auto vb_ = (b);                                                                             \
    if (!(va_ == vb_)) {                                                                        \
      ++g_failures;                                                                             \
      std::printf("  FAIL %s:%d [%s] %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, g_current, \
                  #a, #b, (long long)va_, (long long)vb_);                                      \
    }                                                                                           \
  } while (0)
