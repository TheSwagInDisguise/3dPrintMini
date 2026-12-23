#pragma once

struct Icon;
struct Model { const char *name, *product, *serial; const Icon *pic; };   // product = after "Bambu Lab "
static const int MODEL_COUNT = 16;
extern const Model MODELS[MODEL_COUNT];
extern const Icon *const UNKNOWN_PIC;

// Both return 0 for "don't know", otherwise 1 + the position in MODELS.
int modelFromSerial(const char *serial);
int modelFromProduct(const char *product);
