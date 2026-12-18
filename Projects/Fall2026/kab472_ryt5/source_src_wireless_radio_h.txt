//transport interface hides wifi setup, udp delivery, peer discovery, and diagnostics from game logic.
#ifndef SPORTS_RADIO_H
#define SPORTS_RADIO_H
#include "wireless/wire.h"
bool radio_init(bool ground);
void radio_poll(void);
bool radio_take(WirePacket *packet);
void radio_send(const WirePacket *packet);
uint32_t radio_session(void);
void radio_debug_print(void);
#endif
