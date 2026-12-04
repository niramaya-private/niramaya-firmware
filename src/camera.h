#pragma once
#include <Arduino.h>
#include <string>

enum class CamMode { Scan, Photo };

// Scanning runs by itself once cameraStart() is called: a grab task on core 0 keeps the newest frame, a decode task on core 1
// decodes it (centred crop first, the whole frame on every 4th try) and drops older frames. Nothing is queued.
bool cameraStart();                            // starts the camera in scan mode and both tasks. false if the camera or memory is missing
bool cameraReadQr(std::string& out);           // non blocking. true once when the decode task has read a QR code
// What the scanner has been doing, for the debug view and the serial log. Fields are written by the camera tasks and only read elsewhere.
struct CamStats {
  uint32_t frames = 0;            // frames grabbed since boot
  uint32_t lastFrameMs = 0;       // millis() of the latest frame
  float fps = 0;                  // frames grabbed per second over the last second
  uint32_t attempts = 0;          // frames that were decoded (the camera is faster than the decoder, the rest are dropped)
  int lastCandidates = 0;         // QR-shaped patterns quirc found in the latest attempt
  uint32_t decoded = 0;           // successful decodes since boot
  uint32_t decodedFull = 0;       // of those, how many needed the full frame instead of the centred crop
  uint32_t lastDecodeMs = 0;      // millis() of the latest success
  float decodeMeanMs = 0;         // decode time per attempt, mean and max over the last 5 seconds
  float decodeMaxMs = 0;
  char lastError[32] = "no frame yet";  // quirc's name for the latest failure, or "no code in view"
  char lastText[40] = "";         // first characters of the last decoded text (never the whole code)
  int width = 0, height = 0;
  int sharp = 0;                  // edge strength of the centre of the frame: higher is sharper. Twist the lens until this peaks with the QR at 15 to 20 cm
  int mean = 0;                   // average brightness of the latest frame, 0 black to 255 white. Below about 40 the scene is too dark to scan
};
const CamStats& cameraStats();
// Debug view only. Keep the copy of the latest frame fresh for the next 3 seconds. Without a viewer nothing is copied or encoded.
void cameraViewTouch();
// Latest scan frame as a JPEG for the debug view. Caller frees *jpeg with free(). False when there is no frame yet.
bool cameraSnapshotJpeg(uint8_t** jpeg, size_t* len);
bool cameraPhoto(uint8_t** jpeg, size_t* len); // pauses scanning, takes a full size JPEG, resumes scanning. Caller frees *jpeg with free()
