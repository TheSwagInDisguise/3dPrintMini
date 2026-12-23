#include "messages.h"
#include <Arduino.h>

// Kept in flash as code, text, code, text... to save memory.
static const char STAGES[] PROGMEM =
  "\x01" "Levelling the bed\0" "\x02" "Heating the bed\0" "\x03" "Checking vibration\0" "\x04" "Changing filament\0"
  "\x05" "Paused by the print file\0" "\x06" "Filament ran out\0" "\x07" "Heating the nozzle\0" "\x08" "Calibrating extrusion\0"
  "\x09" "Scanning the bed\0" "\x0a" "Checking first layer\0" "\x0b" "Checking the plate\0" "\x0c" "Calibrating lidar\0"
  "\x0d" "Homing\0" "\x0e" "Cleaning the nozzle\0" "\x0f" "Checking nozzle temp\0" "\x10" "Paused by you\0"
  "\x11" "Front cover fell off\0" "\x12" "Calibrating lidar\0" "\x13" "Calibrating flow\0" "\x14" "Nozzle temp problem\0"
  "\x15" "Bed temp problem\0" "\x16" "Unloading filament\0" "\x17" "Skipped steps detected\0" "\x18" "Loading filament\0"
  "\x19" "Calibrating motors\0" "\x1a" "AMS disconnected\0" "\x1b" "Hotend fan too slow\0" "\x1c" "Chamber temp problem\0"
  "\x1d" "Cooling the chamber\0" "\x1e" "Paused by the print file\0" "\x1f" "Calibrating motors\0" "\x20" "Filament stuck to nozzle\0"
  "\x21" "Filament cutter problem\0" "\x22" "First layer problem\0" "\x23" "Nozzle is clogged\0" "\x27" "Calibrating nozzles\0"
  "\x28" "Levelling the bed\0" "\x2a" "Checking the door\0" "\x2f" "Levelling the bed\0" "\x30" "Levelling the bed\0"
  "\x31" "Heating the chamber\0" "\x32" "Cooling the bed\0" "\x33" "Printing test lines\0" "\x34" "Checking material\0"
  "\x36" "Waiting for the bed\0" "\x39" "Measuring the surface\0" "\x3a" "Warming up\0" "\x3f" "Waiting for the chamber\0"
  "\x40" "Preparing the hotend\0" "\x42" "Cleaning the air\0" "\x45" "Cooling the nozzle\0" "\x48" "Checking the hotend\0"
  "\x49" "Checking the plate\0" "\x4a" "Checking the bed is clear\0" "\x4b" "Checking under the plate\0" "\x4c" "Priming the nozzle\0"
  "\x4d" "Preparing the AMS\0" "\x52" "Settling the bed\0";

struct Err { uint32_t code; char text[28]; };
static const Err ERRORS[] PROGMEM = {
  {0x03004000, "Homing failed"}, {0x03004002, "Bed levelling failed"}, {0x03004005, "Hotend fan problem"},
  {0x03004006, "Nozzle is clogged"}, {0x03004008, "AMS couldn't change colour"}, {0x03004009, "Homing failed"},
  {0x03008001, "Paused by you"}, {0x03008002, "First layer problem"}, {0x03008003, "Spaghetti detected"},
  {0x03008004, "Filament ran out"}, {0x03008005, "Front cover fell off"}, {0x03008006, "Build plate not found"},
  {0x03008007, "Power was lost"}, {0x03008008, "Nozzle temp problem"}, {0x03008009, "Bed temp problem"},
  {0x0300800A, "Waste chute is full"}, {0x0300800B, "Filament cutter stuck"}, {0x0300800C, "Skipped steps detected"},
  {0x0300800D, "Not extruding properly"}, {0x0300800E, "Print file is missing"}, {0x0300800F, "Door is open"},
  {0x03008010, "Hotend fan problem"}, {0x03008011, "Wrong build plate"}, {0x03008014, "Filament stuck to nozzle"},
  {0x03008015, "Filament ran out"}, {0x03008016, "Nozzle is clogged"}, {0x03008017, "Something is on the bed"},
  {0x03008018, "Chamber temp problem"}, {0x03008019, "Build plate not found"}, {0x05004006, "Not enough storage"},
  {0x0500400B, "Couldn't download print"}, {0x05008036, "Sliced for another printer"}, {0x05008051, "Wrong build plate"},
  {0x0C008001, "First layer problem"}, {0x0C008005, "Waste chute is full"}, {0x0C008009, "Build plate not found"}};
// AMS errors: the first half says which AMS and slot, the second half says what happened.
static const Err AMS_ERRORS[] PROGMEM = {
  {0x8001, "Couldn't cut filament"}, {0x8002, "Filament cutter stuck"}, {0x8003, "Couldn't unload filament"},
  {0x8004, "AMS spool is stuck"}, {0x8005, "AMS couldn't feed"}, {0x8006, "Couldn't load filament"},
  {0x8007, "Nozzle may be clogged"}, {0x8010, "AMS spool is stuck"}, {0x8011, "Filament ran out"},
  {0x8012, "AMS slots not matched"}, {0x8013, "Purging took too long"}};

bool stageText(int stage, char *out, size_t n) {
  if (stage <= 0 || stage > 127) return false;
  for (const char *p = STAGES; int c = pgm_read_byte(p); p += strlen_P(p) + 1)
    if (c == stage) { strncpy_P(out, p + 1, n - 1); out[n - 1] = 0; return true; }
  return false;
}
template <size_t N> static bool find(const Err (&list)[N], uint32_t code, char *out, size_t n) {
  for (const Err &e : list)
    if (pgm_read_dword(&e.code) == code) { strncpy_P(out, e.text, n - 1); out[n - 1] = 0; return true; }
  return false;
}
bool errorText(uint32_t code, char *out, size_t n) {
  if (!code) return false;
  if (find(ERRORS, code, out, n)) return true;
  uint8_t part = code >> 24;
  if ((part == 0x07 || part == 0x12 || part == 0x18) && find(AMS_ERRORS, code & 0xFFFF, out, n)) return true;
  snprintf(out, n, "Error %04X-%04X", (unsigned)(code >> 16), (unsigned)(code & 0xFFFF));
  return true;
}
