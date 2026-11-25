#pragma once
#include <Arduino.h>

bool audioBegin();                              // INMP441 on I2S, 16 kHz
void audioStart();                              // begin filling chunks in the background
void audioStop();
// Next finished chunk of 1.5 s (niramaya::kChunkBytes bytes), or nullptr if none is ready. Give it back with audioRelease.
int16_t* audioTake();
void audioRelease(int16_t* chunk);
uint32_t audioDropped();                        // chunks lost because uploads fell behind
