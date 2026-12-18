//configure a polling udp-only network stack with dhcp enabled for hotspot mode.
#ifndef LWIPOPTS_H
#define LWIPOPTS_H
#define NO_SYS 1
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0
#define LWIP_TCP 0
#define LWIP_UDP 1
#include "wifi_config.h"
#define LWIP_DHCP SPORTS_WIFI_HOTSPOT
#define LWIP_DNS 0
#define LWIP_IPV4 1
#define LWIP_IPV6 0
#define LWIP_ICMP 1
#define LWIP_ARP 1
#define LWIP_ETHERNET 1
#define MEM_ALIGNMENT 4
#define MEM_SIZE 8192
#define MEMP_NUM_UDP_PCB 2
#define PBUF_POOL_SIZE 8
#define PBUF_POOL_BUFSIZE 512
#define LWIP_NETIF_STATUS_CALLBACK 1
#define LWIP_NETIF_LINK_CALLBACK 1
#define LWIP_NETIF_HOSTNAME 1
#define LWIP_STATS 0
#define LWIP_CHECKSUM_CTRL_PER_NETIF 0
#define LWIP_CHKSUM_ALGORITHM 3
#endif
