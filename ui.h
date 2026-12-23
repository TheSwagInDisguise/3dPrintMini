#pragma once
#include "state.h"

// Implemented by the sketch: send one row of RGB565 pixels to the panel.
void panelRow(int x, int y, int w, uint16_t *px);
void panelFill(int x, int y, int w, int h, uint16_t c);

extern bool uiClock12;                                           // 3:05 pm instead of 15:05
void uiReset();                                                  // forget what's on screen
void uiMessage(const char *title, const char *l1, const char *l2 = "", const char *l3 = "");
void uiStatus(const PrinterState &s, bool online, long epoch);   // epoch 0 = clock not set
