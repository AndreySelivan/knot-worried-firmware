#include "core/web_guard.h"
#include <cstring>

#include "test.h"

using yweb::check;
using yweb::Guard;

static const char* kAp = "192.168.77.1";

TEST(web_guard_page_request_passes) {
  CHECK(check("192.168.77.1", "http://192.168.77.1", "1", kAp) == Guard::Ok);
  CHECK(check("192.168.77.1", nullptr, "1", kAp) == Guard::Ok);  // XHR/fetch may omit Origin; the header decides
  CHECK(check("192.168.77.1", "", "1", kAp) == Guard::Ok);
  CHECK(check("192.168.77.1:80", "http://192.168.77.1", "1", kAp) == Guard::Ok);
  CHECK(check("192.168.77.1", "http://192.168.77.1:80", "1", kAp) == Guard::Ok);
  CHECK(check("192.0.2.141", "http://192.0.2.141", "1", "192.0.2.141") == Guard::Ok);  // boat network
}

TEST(web_guard_foreign_host_rejected) {
  // DNS rebinding: evil.example.com resolves to the unit; the browser sends its own name.
  CHECK(check("evil.example.com", "http://evil.example.com", "1", kAp) == Guard::BadHost);
  CHECK(check("evil.example.com", nullptr, "1", kAp) == Guard::BadHost);
  // Captive portal probes come with other names: they must not change anything.
  CHECK(check("connectivitycheck.gstatic.com", nullptr, nullptr, kAp) == Guard::BadHost);
  CHECK(check("192.0.2.141", nullptr, "1", kAp) == Guard::BadHost);  // the other interface's address
  CHECK(check("192.168.77.1:8080", nullptr, "1", kAp) == Guard::BadHost);
  CHECK(check("192.168.77.10", nullptr, "1", kAp) == Guard::BadHost);
  CHECK(check(nullptr, nullptr, "1", kAp) == Guard::BadHost);
  CHECK(check("", nullptr, "1", kAp) == Guard::BadHost);
  CHECK(check("192.168.77.1", nullptr, "1", "") == Guard::BadHost);
  CHECK(check("192.168.77.1/x", nullptr, "1", kAp) == Guard::BadHost);
}

TEST(web_guard_foreign_origin_rejected) {
  CHECK(check("192.168.77.1", "http://evil.example.com", "1", kAp) == Guard::BadOrigin);
  CHECK(check("192.168.77.1", "null", "1", kAp) == Guard::BadOrigin);  // sandboxed frame, file://
  CHECK(check("192.168.77.1", "https://192.168.77.1", "1", kAp) == Guard::BadOrigin);
  CHECK(check("192.168.77.1", "http://192.168.77.1:8080", "1", kAp) == Guard::BadOrigin);
  CHECK(check("192.168.77.1", "http://192.168.77.10", "1", kAp) == Guard::BadOrigin);
  CHECK(check("192.168.77.1", "http://", "1", kAp) == Guard::BadOrigin);
}

TEST(web_guard_page_header_required) {
  CHECK(check("192.168.77.1", "http://192.168.77.1", nullptr, kAp) == Guard::NoPageHeader);
  CHECK(check("192.168.77.1", "http://192.168.77.1", "", kAp) == Guard::NoPageHeader);
  CHECK(check("192.168.77.1", nullptr, "0", kAp) == Guard::NoPageHeader);
  CHECK(check("192.168.77.1", nullptr, "yes", kAp) == Guard::NoPageHeader);
}

TEST(web_guard_case_and_texts) {
  CHECK(check("192.168.77.1", "HTTP://192.168.77.1", "1", kAp) == Guard::BadOrigin);  // browsers send lower case
  CHECK(std::strlen(yweb::guardText(Guard::BadHost)) > 10);
  CHECK(std::strstr(yweb::guardText(Guard::BadOrigin), "another site") != nullptr);
}
