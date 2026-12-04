#pragma once
// Debug view of the camera on the local network. Built only with -DNIRAMAYA_VIEW=1 (the esp32s3-view environment).
// It has no login, so a device in the field must not be built with it.
void viewBegin();
void viewHandle();
void viewPush();   // sends the latest frame to the server every 2 seconds so it can be watched from anywhere (admin console, Devices)
