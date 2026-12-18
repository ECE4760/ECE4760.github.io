"""Check actual radio initialization ordering against the SDK's PM reset behavior."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[1]

class RadioInitTests(unittest.TestCase):
    def test_power_save_is_disabled_after_enabling_either_interface(self):
        driver=(ROOT/'src/wireless/radio.c').read_text()
        start=driver.index('bool radio_init(bool ground){')
        end=driver.index('\n}',start)+2
        source=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define SPORTS_WIFI_NO_LOCAL
#include "wireless/wifi_config.h"
#define CYW43_AUTH_WPA2_AES_PSK 1
#define CYW43_ITF_AP 1
#define CYW43_ITF_STA 0
#define CYW43_NONE_PM 0x10
#define ERR_OK 0
#define IP_ADDR_ANY 0
typedef int ip4_addr_t;
static struct { int netif[2]; } cyw43_state;
static struct udp_pcb { int unused; } udp;
static struct udp_pcb *pcb;
static int peer,last_pm_error,active_pm;
static bool is_ground,mode_enabled;
static bool peer_known;
#define SOF_BROADCAST 1
#define ip_set_option(p,option) ((void)0)
static uint32_t boot_session;
static unsigned pm_calls,ap_calls,sta_calls;
static uint32_t get_rand_32(void){return 42;}
static int cyw43_arch_init(void){return 0;}
static void cyw43_arch_enable_ap_mode(const char *ssid,const char *password,int auth){
    ap_calls++;mode_enabled=true;active_pm=2;
}
static void cyw43_arch_enable_sta_mode(void){sta_calls++;mode_enabled=true;active_pm=2;}
static int cyw43_wifi_pm(void *state,int pm){
    assert(mode_enabled);active_pm=pm;pm_calls++;return 0;
}
static void ip4addr_aton(const char *s,ip4_addr_t *ip){*ip=1;}
static void ipaddr_aton(const char *s,int *ip){*ip=1;}
static void netif_set_addr(int *netif,ip4_addr_t *ip,ip4_addr_t *mask,ip4_addr_t *gw){}
static struct udp_pcb *udp_new(void){return &udp;}
static int udp_bind(struct udp_pcb *p,int any,unsigned port){return 0;}
static void receive(void){}
static void udp_recv(struct udp_pcb *p,void (*cb)(void),void *arg){}
'''
        source+=driver[start:end]
        source+=r'''
int main(void){
    assert(radio_init(true));assert(is_ground);assert(active_pm==CYW43_NONE_PM);
    assert(ap_calls==!SPORTS_WIFI_HOTSPOT && sta_calls==SPORTS_WIFI_HOTSPOT && pm_calls==1);
    mode_enabled=false;
    assert(radio_init(false));assert(!is_ground);assert(active_pm==CYW43_NONE_PM);
    assert(ap_calls==!SPORTS_WIFI_HOTSPOT && sta_calls==1+SPORTS_WIFI_HOTSPOT && pm_calls==2);
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory);(path/'radio.c').write_text(source)
            for hotspot in (0,1):
                subprocess.run(['cc','-O2',f'-DSPORTS_WIFI_HOTSPOT={hotspot}','-I'+str(ROOT/'src'),str(path/'radio.c'),'-o',str(path/'radio')],check=True)
                subprocess.run([str(path/'radio')],check=True,capture_output=True)

if __name__=='__main__':unittest.main()
