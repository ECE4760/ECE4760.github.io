

// Includes
#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/ip4_addr.h"
#include "dhcpserver.h"

// Wifi information
//Pico at 192.168.4.1, DHCP gives ips starting at 192.168.4.16
#define AP_SSID "PicoFlightTracker"
#define AP_PASSWORD "flighttracker"
uint32_t country = CYW43_COUNTRY_USA ;
uint32_t auth = CYW43_AUTH_WPA2_MIXED_PSK ;

//give ips
static dhcp_server_t dhcp_server;

// Function for starting the a WiFi access point
int startAccessPoint(uint32_t country, const char *ssid, const char *pass) {
uint32_t auth = CYW43_AUTH_WPA2_MIXED_PSK ;
    // Initialize the hardware
    if (cyw43_arch_init_with_country(country)) {
        printf("Failed to initialize hardware.\n") ;
        return 1 ;
    }

    // Make sure the LED is off
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0) ;

    // Put the device into access point mode
    cyw43_arch_enable_ap_mode(ssid,pass,CYW43_AUTH_WPA2_AES_PSK) ;

    // Print a status message
    printf("connecting . . . \n") ;
    // The AP interface uses the cyw43 driver's default address and netmask
    ip4_addr_t gateway, mask;
    gateway.addr = PP_HTONL(CYW43_DEFAULT_IP_AP_ADDRESS);
    mask.addr = PP_HTONL(CYW43_DEFAULT_IP_MASK);

    //for IP addresses
    dhcp_server_init(&dhcp_server, &cyw43_state.netif[CYW43_ITF_AP], &gateway, &mask) ;

    // Use the LED to indicate the network is up
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1) ;

    // Report the IP, netmask, and AP that we've been assigned
    printf("Pico IP: %s\n", ip4addr_ntoa(&gateway)) ;
    printf("Mask: %s\n", ip4addr_ntoa(&mask)) ;
    printf("Access point: '%s'", ssid) ;

    return 0 ;
}