#include "test.h"

#include <cstring>

int g_checks = 0, g_failures = 0;
const char* g_current = "";

std::vector<TestCase>& testRegistry() {
  static std::vector<TestCase> r;
  return r;
}

int main(int argc, char** argv) {
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int run = 0;
  for (auto& t : testRegistry()) {
    if (filter && !std::strstr(t.name, filter)) continue;
    g_current = t.name;
    int before = g_failures;
    t.fn();
    ++run;
    std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", t.name);
  }
  std::printf("\n%d tests, %d checks, %d failures\n", run, g_checks, g_failures);
  return g_failures ? 1 : 0;
}
