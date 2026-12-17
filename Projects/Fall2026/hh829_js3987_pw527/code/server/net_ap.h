// Server WiFi. Either runs its own access point (default) or joins an
// external hotspot as a station (wifi_local.h, see protocol.h). Static IPs
// in both modes; no DHCP.
#ifndef SNOWRUN_NET_AP_H
#define SNOWRUN_NET_AP_H

// Initialize the wireless chip and start the AP, or start joining the
// external hotspot (non-blocking). Returns 0 on success, nonzero if the chip
// could not be initialized.
int net_ap_init(void);

// Call about once a second. Built-in AP: number of associated stations.
// External hotspot: 1 while joined, 0 otherwise; also rejoins after a drop.
int net_ap_station_count(void);

#endif // SNOWRUN_NET_AP_H
