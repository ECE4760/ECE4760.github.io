"""Exercise the real UDP receive callback with different peers and sessions."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

class DiscoveryTests(unittest.TestCase):
    def test_discovery_validation_and_address_change(self):
        driver = (ROOT/'src/wireless/radio.c').read_text()
        callback = driver[driver.index('static void receive('):driver.index('bool radio_init(')]
        source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "wireless/wire.h"
#define SPORTS_WIFI_HOTSPOT 1
#define SPORTS_LINK_TIMEOUT_US 4000000
#define SPORTS_UDP_PORT 4760
typedef unsigned ip_addr_t;
typedef unsigned short u16_t;
struct udp_pcb {int unused;};
struct pbuf {unsigned tot_len; WirePacket packet;};
static bool is_ground=true,peer_known,available;
static ip_addr_t peer;
static WirePacket incoming;
static uint32_t rx_session,retired_session,rx_sequence,rx_ok,rx_stale,rx_rejected;
static uint64_t last_rx,now=100;
static uint64_t time_us_64(void){return now;}
static bool ip_addr_cmp(const ip_addr_t *a,const ip_addr_t *b){return *a==*b;}
static const char *ipaddr_ntoa(const ip_addr_t *a){return "test peer";}
static void pbuf_copy_partial(struct pbuf *p,void *out,unsigned n,unsigned offset){memcpy(out,&p->packet,n);}
static void pbuf_free(struct pbuf *p){}
'''+callback+r'''
int main(void){
    ip_addr_t a=10,b=11;
    struct pbuf p={.tot_len=sizeof(WirePacket)};
    p.packet=(WirePacket){.magic=WIRE_MAGIC,.version=WIRE_VERSION,.kind=WIRE_STATUS,.session=1,.sequence=1};
    receive(0,0,&p,&a,1);assert(!peer_known); // wrong port
    p.packet.kind=WIRE_COMMAND;receive(0,0,&p,&a,4760);assert(!peer_known); // same role
    p.packet.kind=WIRE_STATUS;receive(0,0,&p,&a,4760);assert(peer_known&&peer==a&&rx_ok==1);
    receive(0,0,&p,&a,4760);assert(rx_ok==1&&rx_stale==1); // duplicate
    p.packet.sequence++;receive(0,0,&p,&b,4760);assert(peer==a&&rx_ok==1); // active peer locked
    now+=4000001;receive(0,0,&p,&b,4760);assert(peer==b&&rx_ok==2); // DHCP address change
    p.packet.session=2;p.packet.sequence=1;receive(0,0,&p,&b,4760);assert(rx_ok==3);
    p.packet.session=1;p.packet.sequence=99;receive(0,0,&p,&b,4760);assert(rx_ok==3); // old boot
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory)
            (path/'discovery.c').write_text(source)
            subprocess.run(['cc','-O2','-I'+str(ROOT/'src'),str(path/'discovery.c'),str(ROOT/'src/wireless/wire.c'),'-lm','-o',str(path/'discovery')],check=True)
            subprocess.run([str(path/'discovery')],check=True,capture_output=True)

if __name__=='__main__':unittest.main()
