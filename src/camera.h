#pragma once
#include <Arduino.h>
#include <string>

enum class CamMode { Scan, Photo };

bool cameraBegin(CamMode mode);               // (re)initialises the sensor for QR scanning or for a full size photo
bool cameraReadQr(std::string& out);           // grabs a frame and tries to decode a QR code. true only when one was read
bool cameraPhoto(uint8_t** jpeg, size_t* len); // caller frees *jpeg with free()
