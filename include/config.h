#pragma once
#include "secrets.h"

// How long a scanned patient stays "ready" before the QR has to be shown again. The server's scan window is 10 minutes.
constexpr unsigned long READY_MS = 9UL * 60UL * 1000UL;
constexpr unsigned long LONG_PRESS_MS = 1200;
constexpr unsigned long DOUBLE_TAP_MS = 450;
constexpr unsigned long RESCAN_SAME_QR_MS = 4000;   // do not spam the server while the same code stays in view
constexpr int CHUNK_QUEUE = 4;                       // 4 chunks of 1.5 s buffered while one is uploading
constexpr int MAX_UPLOAD_FAILURES = 5;               // in a row, then recording stops
