#include "models.h"
#include <string.h>
#include "pics.h"

const Icon *const UNKNOWN_PIC = &PicBox;

const Model MODELS[MODEL_COUNT] = {
  {"A1 mini", "A1 mini", "030", &PicMini},   {"A1", "A1", "039", &PicGantry},       {"A2L", "A2L", "26A", &PicGantryL},
  {"P1P", "P1P", "01S", &PicFrame},          {"P1S", "P1S", "01P", &PicBox},        {"P2S", "P2S", "22E", &PicBox},
  {"P3C", "P3C", "331", &PicRack},           {"X1", "X1", "00W", &PicBox},          {"X1C", "X1-Carbon", "00M", &PicBox},
  {"X1E", "X1E", "03W", &PicBox},            {"X2D", "X2D", "20P", &PicBox2},       {"H2S", "H2S", "093", &PicBig},
  {"H2D", "H2D", "094", &PicBig2},           {"H2D Pro", "H2D Pro", "239", &PicBig2}, {"H2C", "H2C", "31B", &PicBig2},
  {"H3C", "H3C", "32X", &PicBigRack}};

int modelFromSerial(const char *s) {
  for (int i = 0; i < MODEL_COUNT; i++) if (!strncmp(s, MODELS[i].serial, 3)) return i + 1;
  return 0;
}
int modelFromProduct(const char *s) {
  if (strncmp(s, "Bambu Lab ", 10)) return 0;
  for (int i = 0; i < MODEL_COUNT; i++) if (!strcmp(s + 10, MODELS[i].product)) return i + 1;
  return 0;
}
