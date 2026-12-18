/**
 * Copyright (c) 2022 Andrew McDonnell
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

// Standard libraries
#include <string.h>
#include "pico/sync.h"
// LWIP libraries
#include "lwip/pbuf.h"
#include "lwip/udp.h"
// Pico SDK hardware support libraries
#include "hardware/sync.h"
// Our header for making WiFi access point
#include "connect.h"
// Protothreads
#include "pt_cornell_rp2040_v1_4.h"

// Port we listen on
#define UDP_PORT 5005
#define BEACON_TARGET "172.20.10.2"

// Maximum length of our message
#define MSG_LEN_MAX 127

// Number of received messages we can hold before dropping new ones
#define RX_QUEUE_LEN 16

// Protocol control block for UDP receive connection
static struct udp_pcb *udp_rx_pcb;

// Buffer in which to copy received messages.. we use a ring buffer
static char rx_queue[RX_QUEUE_LEN][MSG_LEN_MAX + 1];
static volatile uint32_t rx_head = 0;
static volatile uint32_t rx_tail = 0;
static volatile uint32_t rx_dropped = 0;
semaphore_t new_message ;

static ip_addr_t last_peer_addr;
static u16_t last_peer_port = 0;

static void udpecho_raw_recv(void *arg, struct udp_pcb *upcb, struct pbuf *p,
                 const ip_addr_t *addr, u16_t port)
{
  LWIP_UNUSED_ARG(arg);
  LWIP_UNUSED_ARG(upcb);

  if (p == NULL){ return;}

  // check who to reply to
  ip_addr_copy(last_peer_addr, *addr);
  last_peer_port = port;

  if (rx_head - rx_tail >= RX_QUEUE_LEN) { //not full
    rx_dropped++;
  } else {
    char *slot = rx_queue[rx_head % RX_QUEUE_LEN];
    // Copy the bytes that arrived
    u16_t len = pbuf_copy_partial(p, slot, MSG_LEN_MAX, 0);
    slot[len] = '\0';
    rx_head++;
    PT_SEM_SDK_SIGNAL(pt, &new_message) ;
  }
  // Free the PBUF
  pbuf_free(p);
}

// ===================================
// Define the recv callback 
void  udpecho_raw_init(void)
{
  // Initialize the RX protocol control block
  udp_rx_pcb  = udp_new_ip_type(IPADDR_TYPE_ANY);

  // Make certain that the pcb has initialized, else print a message
  if (udp_rx_pcb != NULL) {
    // Listen on every interface just to be safe
    err_t err = udp_bind(udp_rx_pcb, IP_ANY_TYPE, UDP_PORT);
    // Check that the bind was successful, else print a message
    if (err == ERR_OK) {
      // Setup the receive callback function
      udp_recv(udp_rx_pcb, udpecho_raw_recv, NULL);
      printf("listening on port %d\n", UDP_PORT);
    } else {
      printf("bind error");
    }
  } else {
    printf("udp_rx_pcb error");
  }
}

static PT_THREAD (protothread_receive(struct pt *pt))
{
  // Begin thread
  PT_BEGIN(pt) ;

  static uint32_t reported_drops = 0;

  while(1) {
    // Wait for a message
    PT_SEM_SDK_WAIT(pt, &new_message) ;

    // Print oldest received message
    printf("%s\n", rx_queue[rx_tail % RX_QUEUE_LEN]);
    rx_tail++;

    if (rx_dropped != reported_drops) {
      reported_drops = rx_dropped;
      printf("(%lu messages dropped so far)\n", (unsigned long)reported_drops);
    }
  }

  // End thread
  PT_END(pt) ;
}

static PT_THREAD (protothread_send(struct pt *pt))
{
    // Begin thread
    PT_BEGIN(pt) ;

    // Make a static local UDP protocol control block
    static struct udp_pcb* pcb;
    // Initialize that protocol control block
    pcb = udp_new() ;

    while(1) {
        // Prompt the user
        sprintf(pt_serial_out_buffer, "> ");
        serial_write ;

        // Perform a non-blocking serial read for a string
        serial_read ;

        if (last_peer_port == 0) {
            printf("Nothing has been sent\n");
            continue;
        }

        // Allocate a PBUF
        struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, MSG_LEN_MAX+1, PBUF_RAM);
        if (p == NULL) {
            printf("Out of memory\n");
            continue;
        }

        // Pointer to the payload of the pbuf
        char *req = (char *)p->payload;

        // Clear the pbuf payload
        memset(req, 0, MSG_LEN_MAX+1);

        // Fill the pbuf payload
        snprintf(req, MSG_LEN_MAX, "%s: %s \n",
          ip4addr_ntoa(netif_ip_addr4(netif_default)), pt_serial_in_buffer);

        // Send the UDP packet
        cyw43_arch_lwip_begin();
        err_t er = udp_sendto(pcb, p, &last_peer_addr, last_peer_port);
        cyw43_arch_lwip_end();

        // Free the PBUF
        pbuf_free(p);

        // Check for errors
        if (er != ERR_OK) {
            printf("Failed to send UDP packet! error=%d", er);
        } 
    }
    // End thread
    PT_END(pt) ;
}


int main() {

    // Initialize stdio
    stdio_init_all();

    //ceate our WiFi network
    if (startAccessPoint(country, AP_SSID, AP_PASSWORD)) {
      printf("Failed to start access point.\n") ;
    }

    // Counting semaphore: one count per queued message
    sem_init(&new_message, 0, RX_QUEUE_LEN) ;

    //============================
    // UDP recenve callback
    cyw43_arch_lwip_begin();
    udpecho_raw_init();
    cyw43_arch_lwip_end();

    // Add threads, start scheduler
    pt_add_thread(protothread_send) ;
    pt_add_thread(protothread_receive) ;
    pt_schedule_start ;

    return 0;
}