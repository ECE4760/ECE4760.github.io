//input initialization and update interface; call the update regularly from the main loop.
#ifndef SPORTS_INPUT_H
#define SPORTS_INPUT_H
#include <stdint.h>

void app_input_init(uint64_t now);
void app_update_input(uint64_t now);
#endif
