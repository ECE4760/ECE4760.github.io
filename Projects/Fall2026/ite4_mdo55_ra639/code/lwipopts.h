// lwipopts.h - settings for the lwIP network library (required by every Pico W network)

#ifndef _LWIPOPTS_H
#define _LWIPOPTS_H

// no operating system: lwIP runs from callbacks in the background
#define NO_SYS                      1

// we use the raw callback API, not sockets
#define LWIP_SOCKET                 0

// background (interrupt-driven) mode can't use the C library's malloc
#define MEM_LIBC_MALLOC             0

// memory alignment for the ARM processor
#define MEM_ALIGNMENT               4

// heap for lwIP (bytes): room for ~16 KB of data in flight, so pages and live streams are not held back
#define MEM_SIZE                    32000

// tcp segments that can be queued
#define MEMP_NUM_TCP_SEG            32

// packets waiting for an address lookup
#define MEMP_NUM_ARP_QUEUE          10

// receive buffers
#define PBUF_POOL_SIZE              24

// open TCP connections (page + event stream + spares)
#define MEMP_NUM_TCP_PCB            16

// udp sockets (DHCP server + spares)
#define MEMP_NUM_UDP_PCB            4

// ethernet-style addressing over Wi-Fi
#define LWIP_ARP                    1
#define LWIP_ETHERNET               1

// allow ping
#define LWIP_ICMP                   1
#define LWIP_RAW                    1

// tcp window and buffer sizes (8 full packets: the web page fits in one go)
#define TCP_MSS                     1460
#define TCP_WND                     (8 * TCP_MSS)
#define TCP_SND_BUF                 (8 * TCP_MSS)
#define TCP_SND_QUEUELEN            ((4 * (TCP_SND_BUF) + (TCP_MSS - 1)) / (TCP_MSS))

// callbacks the Wi-Fi driver needs
#define LWIP_NETIF_STATUS_CALLBACK  1
#define LWIP_NETIF_LINK_CALLBACK    1
#define LWIP_NETIF_HOSTNAME         1
#define LWIP_NETCONN                0

// no statistics
#define MEM_STATS                   0
#define SYS_STATS                   0
#define MEMP_STATS                  0
#define LINK_STATS                  0
#define LWIP_STATS                  0

// fast checksum routine
#define LWIP_CHKSUM_ALGORITHM       3

// protocols
#define LWIP_DHCP                   1
#define LWIP_IPV4                   1
#define LWIP_TCP                    1
#define LWIP_UDP                    1
#define LWIP_DNS                    1
#define LWIP_TCP_KEEPALIVE          1
#define LWIP_NETIF_TX_SINGLE_PBUF   1
#define DHCP_DOES_ARP_CHECK         0
#define LWIP_DHCP_DOES_ACD_CHECK    0

// check for lost packets every 100 ms instead of every 500 ms (a lost packet at a distance
// otherwise freezes the live data for half a second or more)
#define TCP_TMR_INTERVAL            50

// first resend wait before the link speed is known: 1 s instead of 3 s
#define LWIP_TCP_RTO_TIME           1000

#endif