#pragma once
#include <stddef.h>
#include <stdint.h>

// Short plain-English texts. Both return false when there is nothing to say.
bool stageText(int stage, char *out, size_t n);        // what the printer is doing (stg_cur)
bool errorText(uint32_t code, char *out, size_t n);    // why it stopped (print_error)
