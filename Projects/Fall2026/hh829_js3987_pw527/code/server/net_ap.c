#include "net_ap.h"

#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"

#include "protocol.h"

#define MAX_STATIONS 8

// External hotspot: give up on a join attempt after this long and retry.
#define JOIN_TIMEOUT_MS 15000

static void set_static_ip(int itf) {
    ip4_addr_t ip, mask, gw;
    ip4addr_aton(SKI_SERVER_IP, &ip);
    ip4addr_aton(SKI_NETMASK, &mask);
    ip4addr_aton(SKI_GATEWAY_IP, &gw);
    cyw43_arch_lwip_begin();
    netif_set_addr(&cyw43_state.netif[itf], &ip, &mask, &gw);
    cyw43_arch_lwip_end();
}

#if SKI_WIFI_EXTERNAL_AP

static bool joined = false;
static absolute_time_t join_started;

static void start_join(void) {
    printf("[net] joining hotspot \"%s\" ...\n", SKI_WIFI_SSID);
    int err = cyw43_arch_wifi_connect_async(SKI_WIFI_SSID, SKI_WIFI_PASSWORD,
                                            CYW43_AUTH_WPA2_AES_PSK);
    if (err) printf("[net] join request failed (%d)\n", err);
    join_started = get_absolute_time();
}

int net_ap_init(void) {
    if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) {
        printf("[net] wireless chip init failed\n");
        return 1;
    }
    cyw43_arch_enable_sta_mode();
    set_static_ip(CYW43_ITF_STA);
    start_join();   // non-blocking, so VGA starts even if the hotspot is off
    return 0;
}

int net_ap_station_count(void) {
    cyw43_arch_lwip_begin();
    int status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    cyw43_arch_lwip_end();

    if (status == CYW43_LINK_UP) {
        if (!joined) {
            joined = true;
#if SKI_WIFI_POWERSAVE_OFF
            cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);   // joining can reset it
#endif
            printf("[net] joined hotspot \"%s\", IP %s, power save %s\n",
                   SKI_WIFI_SSID, SKI_SERVER_IP,
                   SKI_WIFI_POWERSAVE_OFF ? "off" : "on");
        }
        return 1;
    }

    if (joined) {
        joined = false;
        printf("[net] hotspot link lost\n");
        start_join();
    } else if (status == CYW43_LINK_FAIL || status == CYW43_LINK_NONET ||
               status == CYW43_LINK_BADAUTH ||
               absolute_time_diff_us(join_started, get_absolute_time())
                   > (int64_t)JOIN_TIMEOUT_MS * 1000) {
        printf("[net] hotspot join failed (status %d), retrying\n", status);
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
        start_join();
    }
    return 0;
}

#else  // built-in access point

int net_ap_init(void) {
    if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) {
        printf("[net] wireless chip init failed\n");
        return 1;
    }

    cyw43_arch_enable_ap_mode(SKI_WIFI_SSID, SKI_WIFI_PASSWORD,
                              CYW43_AUTH_WPA2_AES_PSK);

    // The driver already defaults the AP to 192.168.4.1; set it from
    // protocol.h anyway so the config header stays the single source.
    set_static_ip(CYW43_ITF_AP);

#if SKI_WIFI_POWERSAVE_OFF
    cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);
#endif

    printf("[net] AP \"%s\" up, IP %s, power save %s\n", SKI_WIFI_SSID,
           SKI_SERVER_IP, SKI_WIFI_POWERSAVE_OFF ? "off" : "on");
    return 0;
}

int net_ap_station_count(void) {
    uint8_t macs[6 * MAX_STATIONS];
    int num = MAX_STATIONS;   // in: buffer capacity, out: stations found
    cyw43_wifi_ap_get_stas(&cyw43_state, &num, macs);
    return num;
}

#endif
