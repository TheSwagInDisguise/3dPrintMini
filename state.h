#pragma once
#include <Arduino.h>

struct PrinterState {
  char job[64] = "";
  char gcode[16] = "";       // IDLE, PREPARE, SLICING, RUNNING, PAUSE, FINISH, FAILED
  int pct = 0, remain = 0;   // percent, minutes
  int layer = 0, layers = 0;
  int model = 0;             // position in MODELS + 1, 0 = unknown
  int extruder = 0;          // which nozzle is in use on multi-nozzle printers
  uint32_t heads[2] = {0, 0};  // packed temperatures per nozzle, newer printers only
  bool packed = false;         // the plain nozzle_temper can be the wrong nozzle on those
  int nozzle = 0, nozzleT = 0, bed = 0, bedT = 0;
  // Filament colours, remembered because reports only carry what changed.
  struct Spool { uint8_t unit, tray; uint16_t color; bool known; } spools[24] = {};
  int trayNow = 255;         // old style: AMS * 4 + tray, 254 = external spool, 255 = none
  int32_t snow[2] = {-1, -1};  // new style, per nozzle: AMS << 8 | tray
  void setSpool(int unit, int tray, const char *rgba);
  bool filament(uint16_t &color) const;   // false = not known
  // The colour this print last used. Printers unload at the end and during colour changes.
  uint16_t printColor = 0;
  bool printColorKnown = false;
  int stage = -1;            // stg_cur: heating, levelling, why it paused...
  uint32_t error = 0;        // print_error, kept while paused or failed
  int humidity = 0;          // dampest AMS in %, 0 = not reported
  bool message(char *out, size_t n) const;   // stage or problem to show instead of the job name
  bool problem() const;                      // stopped, and not because you asked
  bool cancelled = false;    // a "failed" print that was really stopped by hand
  bool seen = false;         // got at least one status report
  bool stale = false;        // finished a while ago: show the clock again
  bool active() const { return !strcmp(gcode, "RUNNING") || !strcmp(gcode, "PAUSE") || !strcmp(gcode, "PREPARE") || !strcmp(gcode, "SLICING"); }
  bool ended() const { return !strcmp(gcode, "FINISH") || !strcmp(gcode, "FAILED"); }
  bool showsJob() const { return active() || (!stale && ended()); }
};
