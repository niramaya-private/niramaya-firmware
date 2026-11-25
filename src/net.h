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
Resp apiPostRaw(const String& pathWithQuery, const uint8_t* data, size_t len);   // octet-stream, for audio
Resp apiPostMultipart(const String& path, const String& qr, const uint8_t* jpeg, size_t len, const char* filename);
