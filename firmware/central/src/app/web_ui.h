#pragma once
// t_web: HTTP server with the page and its JSON API.

namespace web_ui {

void setDeviceId(const char* id);
// True when the current request may change state (D103: Host, Origin, X-YM-Page); otherwise false and,
// with reply, answers 403. For handlers registered outside web_ui (ota.cpp).
bool allowWrite(bool reply);
void taskFn(void*);

}  // namespace web_ui
