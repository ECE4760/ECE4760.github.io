// WiFi station side of the client: join the server's AP with a static IP and
// rejoin automatically after the link drops.
#ifndef SNOWRUN_NET_CLIENT_H
#define SNOWRUN_NET_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

// Initialize the wireless chip and start the first join attempt.
// Returns 0 on success, nonzero if the chip could not be initialized.
int net_client_init(void);

// Call often from the main loop. Tracks the link and rejoins when needed.
void net_client_poll(void);

// True while associated with the AP and holding the static IP.
bool net_client_is_connected(void);

// Send one UDP datagram to the server's data port. Returns true if lwIP
// accepted it (not a delivery guarantee). Does nothing while disconnected.
bool net_client_send(const void *data, uint16_t len);

// Signal strength of the link to the AP in dBm, or 0 if not connected or
// the chip did not answer.
int net_client_rssi(void);

#endif // SNOWRUN_NET_CLIENT_H
