//raw lwIP is confined to core 0 using pico_cyw43_arch_lwip_poll.
#include "wireless/radio.h"
#include "wifi_config.h"
#include "pico/cyw43_arch.h"
#include "pico/rand.h"
#include "lwip/udp.h"
#include "lwip/netif.h"
#include <string.h>
#include <stdio.h>
//this transport runs only on core 0; lwIP receives packets during radio_poll().
static struct udp_pcb *pcb;
static ip_addr_t peer;
static bool is_ground,available;
//keep the latest accepted packet in a mailbox for the application to consume.
static WirePacket incoming;
static uint32_t boot_session,rx_session,retired_session,rx_sequence;
static uint64_t reconnect_at;
static uint32_t tx_ok,tx_failed,rx_ok,rx_rejected,rx_stale;
static uint64_t last_rx,last_poll,max_poll_gap_us;
static int last_link_status=100;
static int last_join_error;
static int last_pm_error;
static bool peer_known;
static uint64_t discovery_at;
static bool station_mode(void){return SPORTS_WIFI_HOTSPOT||!is_ground;}
//validate role, packet layout, sender, and ordering before exposing a packet to the game.
static void receive(void *arg,struct udp_pcb *u,struct pbuf *p,const ip_addr_t *addr,u16_t port){
    (void)arg;(void)u;
    WirePacket packet;
    bool accepted=false,stale=false;
    bool same_peer=ip_addr_cmp(addr,&peer);
    //in hotspot mode, learn a sender initially or after a timeout; otherwise retain the active peer.
    bool discover=SPORTS_WIFI_HOTSPOT&&(!peer_known||time_us_64()-last_rx>SPORTS_LINK_TIMEOUT_US);
    if(p && port==SPORTS_UDP_PORT && (same_peer||discover) && p->tot_len==sizeof(packet)){
        pbuf_copy_partial(p,&packet,sizeof(packet),0);
        if(wire_valid(&packet,sizeof(packet),is_ground?WIRE_STATUS:WIRE_COMMAND)){
            //reject reordered duplicates before replacing the latest-state mailbox.
            stale=packet.session==retired_session ||
                (packet.session==rx_session&&!wire_newer(packet.sequence,rx_sequence));
            if(!stale){
                if(SPORTS_WIFI_HOTSPOT&&(!peer_known||!same_peer)){
                    peer=*addr;peer_known=true;
                    printf("# UDP peer discovered: %s\n",ipaddr_ntoa(&peer));
                }
                if(packet.session!=rx_session){retired_session=rx_session;rx_session=packet.session;}
                rx_sequence=packet.sequence;incoming=packet;available=true;
                rx_ok++;last_rx=time_us_64();accepted=true;
            }
        }
    }
    if(p){if(stale)rx_stale++;else if(!accepted)rx_rejected++;pbuf_free(p);}
}
//select direct AP/station operation or two hotspot clients, then bind the shared UDP port.
bool radio_init(bool ground){
    is_ground=ground;boot_session=get_rand_32();if(!boot_session)boot_session=1;
    if(cyw43_arch_init())return false;
    if(ground&&!SPORTS_WIFI_HOTSPOT)cyw43_arch_enable_ap_mode(SPORTS_WIFI_SSID,SPORTS_WIFI_PASSWORD,CYW43_AUTH_WPA2_AES_PSK);
    else cyw43_arch_enable_sta_mode();
    //bringing up the first interface installs CYW43_DEFAULT_PM. Override it
    //afterward so the low-latency link really stays out of power-save mode.
    last_pm_error=cyw43_wifi_pm(&cyw43_state,CYW43_NONE_PM);
    if(last_pm_error)printf("# Wi-Fi power-save disable failed / result=%d\n",last_pm_error);
    //direct mode uses fixed addresses. Hotspot mode lets the SDK DHCP client obtain an address.
    if(!SPORTS_WIFI_HOTSPOT){
    ip4_addr_t ip,mask,gw;
    ip4addr_aton(ground?SPORTS_GROUND_IP:SPORTS_CONTROLLER_IP,&ip);
    ip4addr_aton("255.255.255.0",&mask);ip4addr_aton(SPORTS_GROUND_IP,&gw);
    netif_set_addr(&cyw43_state.netif[ground?CYW43_ITF_AP:CYW43_ITF_STA],&ip,&mask,&gw);
    ipaddr_aton(ground?SPORTS_CONTROLLER_IP:SPORTS_GROUND_IP,&peer);
    peer_known=true;
    }else ipaddr_aton("255.255.255.255",&peer);
    pcb=udp_new();if(!pcb)return false;
    if(udp_bind(pcb,IP_ADDR_ANY,SPORTS_UDP_PORT)!=ERR_OK)return false;
    udp_recv(pcb,receive,NULL);
    ip_set_option(pcb,SOF_BROADCAST);
    printf("# %s / Wi-Fi %s / %s / UDP %u\n",ground?"GROUND STATION":"CONTROLLER",SPORTS_WIFI_SSID,SPORTS_WIFI_HOTSPOT?"hotspot DHCP + peer discovery":"direct static IP",SPORTS_UDP_PORT);
    return true;
}
uint32_t radio_session(void){return boot_session;}
//pump the polling Wi-Fi stack and retry joining every five seconds while disconnected.
void radio_poll(void){
    uint64_t now=time_us_64();
    if(last_poll&&now-last_poll>max_poll_gap_us)max_poll_gap_us=now-last_poll;
    last_poll=now;
    cyw43_arch_poll();
    if(station_mode()){
        int status=cyw43_wifi_link_status(&cyw43_state,CYW43_ITF_STA);
        if(status!=last_link_status){
            last_link_status=status;
            printf("# Wi-Fi state=%d (0=down 1=joined -1=failed -2=no AP -3=bad password)\n",status);
        }
        if(time_us_64()>=reconnect_at){
            if(status!=CYW43_LINK_JOIN && status!=CYW43_LINK_UP){
                last_join_error=cyw43_arch_wifi_connect_async(SPORTS_WIFI_SSID,SPORTS_WIFI_PASSWORD,CYW43_AUTH_WPA2_AES_PSK);
                printf("# Wi-Fi join requested / result=%d\n",last_join_error);
            }
            reconnect_at=time_us_64()+5000000;
        }
    }
}
//consume the latest status/command once; repeated result packets are deduplicated by the application.
bool radio_take(WirePacket *p){if(!available)return false;*p=incoming;available=false;return true;}
//use discovery broadcasts before pairing and unicast once the other board is known.
void radio_send(const WirePacket *packet){
    struct netif *n=&cyw43_state.netif[station_mode()?CYW43_ITF_STA:CYW43_ITF_AP];
    if(SPORTS_WIFI_HOTSPOT&&(!netif_is_link_up(n)||ip4_addr_isany_val(*netif_ip4_addr(n))))return;
    ip_addr_t destination=peer;
    if(SPORTS_WIFI_HOTSPOT&&(!peer_known||time_us_64()-last_rx>SPORTS_LINK_TIMEOUT_US)){
        //repeat discovery at 4 Hz until the opposite role answers, then unicast.
        uint64_t now=time_us_64();if(now<discovery_at)return;discovery_at=now+250000;
        ipaddr_aton("255.255.255.255",&destination);
    }
    struct pbuf *p=pbuf_alloc(PBUF_TRANSPORT,sizeof(*packet),PBUF_RAM);
    if(!p){tx_failed++;return;}
    err_t result=pbuf_take(p,packet,sizeof(*packet));
    if(result==ERR_OK)result=udp_sendto(pcb,p,&destination,SPORTS_UDP_PORT);
    if(result==ERR_OK)tx_ok++;else tx_failed++;
    pbuf_free(p);
}
//report network state and counters without printing the Wi-Fi password.
void radio_debug_print(void){
    struct netif *n=&cyw43_state.netif[station_mode()?CYW43_ITF_STA:CYW43_ITF_AP];
    printf("# NETWORK mode=%s peer=%s discovered=%u\n",SPORTS_WIFI_HOTSPOT?"hotspot DHCP":"direct AP",ipaddr_ntoa(&peer),peer_known);
    printf("# RADIO role=%s ip=%s netif_up=%u link_up=%u sta_wifi=%d join_error=%d pm_error=%d "
           "tx_ok=%lu tx_failed=%lu rx_ok=%lu rejected=%lu stale=%lu rx_age_ms=%lld max_poll_gap_us=%llu\n",
           is_ground?"GROUND":"CONTROLLER",ip4addr_ntoa(netif_ip4_addr(n)),
           !!netif_is_up(n),!!netif_is_link_up(n),
           station_mode()?cyw43_wifi_link_status(&cyw43_state,CYW43_ITF_STA):-99,last_join_error,last_pm_error,
           (unsigned long)tx_ok,(unsigned long)tx_failed,(unsigned long)rx_ok,
           (unsigned long)rx_rejected,(unsigned long)rx_stale,
           rx_ok?(long long)((time_us_64()-last_rx)/1000):-1LL,(unsigned long long)max_poll_gap_us);
    max_poll_gap_us=0; //maximum since previous DIAG
}
