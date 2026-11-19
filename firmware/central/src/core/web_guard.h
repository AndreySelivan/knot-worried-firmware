#pragma once
// Requests that change the unit's state (D103): the page's own requests only.
//  1. Host must be the address the request came to (the unit's IP on this connection, ":80" allowed): a web page
//     whose name resolves to the unit (DNS rebinding) sends its own name as Host.
//  2. If Origin is present, it must be "http://" + that same host.
//  3. The page header X-YM-Page: 1 must be present. A page of another site cannot add a custom header to a
//     cross-site request without a CORS preflight, and the unit never answers OPTIONS with CORS headers.
// Pure logic, no Arduino: tested on the host (tests/host/test_web_guard.cpp).
#include <stddef.h>
#include <stdint.h>

namespace yweb {

constexpr const char* kPageHeader = "X-YM-Page";
constexpr const char* kPageHeaderValue = "1";

enum class Guard : uint8_t { Ok, BadHost, BadOrigin, NoPageHeader };

// host: the Host header (nullptr or "" = missing); origin: Origin header (nullptr or "" = not sent);
// page: value of X-YM-Page (nullptr or "" = missing); localIp: dotted address the connection was accepted on.
Guard check(const char* host, const char* origin, const char* page, const char* localIp);
const char* guardText(Guard g);  // short English reason for the 403 answer

}  // namespace yweb
