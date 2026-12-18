//abstract controller transport so application code reads controls and requests work through one interface.
#ifndef SPORTS_INPUT_SOURCE_H
#define SPORTS_INPUT_SOURCE_H
#include <stdbool.h>
#include "common/control.h"
bool source_connected(void);
unsigned source_axis(unsigned channel);
bool source_take_select(void);
void source_request(unsigned operation);
void source_poll(void);
void source_debug(void);
#endif
