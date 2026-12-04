#pragma once
#include <Arduino.h>

struct Resp {
  int status = 0;          // HTTP status, 0 when the network failed
  String body;
  String code;             // the API's stable error code, empty on success
};

bool netBegin();                                   // WiFi, then the clock (signing needs real time)
bool netUp();
Resp apiPostJson(const String& path, const String& json);
Resp apiGet(const String& pathWithQuery);          // signed GET, over one reused connection
Resp apiPostMultipart(const String& path, const String& qr, const String& commandId, const uint8_t* jpeg, size_t len, const char* filename);
