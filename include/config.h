#pragma once
#include "secrets.h"

// How long a scanned patient stays "ready" before the QR has to be shown again. The server's scan window is 10 minutes.
constexpr unsigned long READY_MS = 9UL * 60UL * 1000UL;
constexpr unsigned long RESCAN_SAME_QR_MS = 4000;   // do not spam the server while the same code stays in view
constexpr unsigned long POLL_MS = 1500;             // while a patient is ready, ask the server for work this often
