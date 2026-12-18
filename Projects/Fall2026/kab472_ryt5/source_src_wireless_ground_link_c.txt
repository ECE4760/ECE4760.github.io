//translate wireless controller status into game events and send requested work back.
#include "app/app.h"
#include "app/input_source.h"
#include "games/bowling/session.h"
#include "games/bowling/collection.h"
#include "games/session.h"
#include "games/session.h"
#include "ui/draw.h"
#include "pico/stdlib.h"
#include "radio.h"
#include "wifi_config.h"
#include <stdio.h>

//track the controller boot session, command acknowledgments, and last usable input.
static WirePacket remote_packet;
static uint32_t remote_session,remote_sequence,remote_request=1,remote_operation=OP_STOP;
static uint32_t remote_select_seen,remote_menu_seen,remote_applied;
static uint64_t remote_seen,remote_send_at,remote_request_since;
static bool remote_acked;
static uint64_t physics_last_us;
static bool remote_connected,remote_press;
//increment the request ID so the controller treats this operation as new work.
void source_request(unsigned op){
    remote_request++;remote_operation=op;remote_applied=0;remote_acked=false;remote_request_since=time_us_64();
}
//called both from the main loop and between physics batches. Only transports
//packets; never consumes application events or takes app_lock (simulation holds it).
static void source_service(void){
    radio_poll();uint64_t now=time_us_64();
    if(remote_session&&now>=remote_send_at){
        WirePacket c={0};c.magic=WIRE_MAGIC;c.version=WIRE_VERSION;c.kind=WIRE_COMMAND;
        c.session=radio_session();c.sequence=(uint32_t)(now/1000);c.target=remote_session;
        c.request=remote_request;c.operation=remote_operation;
        //tell the controller whether a red-button hold should record a throw in the current UI.
        c.phase=game_view(app.view)&&calibrated&&!game_over(&app)&&!app_playback_active()&&
            app.state!=CALIBRATING&&!(app.collecting&&(app.collection_review||app.collection_saving||collection_total()>=20))&&
            !(app.view==BOWLING_TUNING_VIEW&&!app.collecting&&app.tuning_index==7);radio_send(&c);remote_send_at=now+100000;
    }
}
void source_poll(void){
    //keep Wi-Fi serviced during physics calculations as well as ordinary main-loop passes.
    bowl_set_service_hook(source_service);
    source_service();uint64_t now=time_us_64();WirePacket p;
    if(radio_take(&p)){
        bool fresh=!remote_connected||p.session!=remote_session;
        if(fresh||wire_newer(p.sequence,remote_sequence)){
            //on reconnect, synchronize event counters so old button presses are not replayed.
            if(fresh){
                if(app.collecting&&!app.collection_saving){mutex_enter_blocking(&app_lock);collection_cancel();mutex_exit(&app_lock);}
                source_request(OP_STOP);remote_select_seen=p.select_count;remote_menu_seen=p.menu_count;
                mutex_enter_blocking(&app_lock);app.has_shot=false;mutex_exit(&app_lock);
            }
            remote_session=p.session;remote_sequence=p.sequence;remote_seen=now;remote_connected=true;remote_packet=p;
            healthy=p.healthy;calibrated=p.calibrated;
            mutex_enter_blocking(&app_lock);
            app.sensor_ok=healthy;app.is_calibrated=calibrated;app.wireless_connected=true;
            //only apply results that acknowledge this ground station and its current request.
            if(p.target==radio_session()&&p.request==remote_request){
                remote_acked=true;
                collection_receive(&p);
                if(p.state==PLAYING){
                    //simulate and score each throw once, even though its result is sent repeatedly.
                    if(remote_applied!=p.request&&remote_operation==OP_THROW&&game_view(app.view)){
                        app.shot=p.shot;app.has_shot=true;shot_seed=p.sequence;uint64_t physics_started=time_us_64();
                        collection_result();game_finish_throw();physics_last_us=time_us_64()-physics_started;remote_applied=p.request;
                        if(toss_view(app.view)){
                            const TossGame *g=app.view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
                            printf("RESULT,game=%s,power=%.3f,hook=%.3f,made=%u,score=%u,attempts=%u,game_over=%u\n",
                                app.view==BASKETBALL_VIEW?"basketball":"cup_pong",app.shot.power,app.shot.hook,
                                app.toss.made,g->score,g->attempts,g->over);
                        }else printf("%s,%s,power=%.3f,hook=%.3f,peak=%.3f,first_pin=%d,pins_down=%u,frame=%u,roll=%u,score=%u,game_over=%u\n",app.view==BOWLING_TUNING_VIEW?"TUNING_RESULT":"RESULT",bowl_labels[app.shot.label],app.shot.power,app.shot.hook,app.shot.peak,app.path.pin+1,app.path.knocked,app.before_roll.frame+1,app.before_roll.ball+1,app.game.total,app.game.over);
                    }
                }else app.state=p.state;
                app.countdown=p.countdown;app.phase=p.phase;app.samples=p.samples;
                app.errors=p.errors;app.missed=p.missed;app.rail=p.rail;
            }
            mutex_exit(&app_lock);
            if(p.target==radio_session()&&p.request==remote_request&&remote_applied!=p.request){
                if(remote_operation==OP_CAL&&(p.state==READY||p.state==NEED_CAL||p.state==SENSOR_ERROR)){
                    remote_applied=p.request;
                    if(p.calibrated)puts("CAL,OK - Controller calibrated. Press RED or Enter to bowl.");
                    else printf("ERR,Calibration failed: %s\n",p.calibration_error);
                }else if(remote_operation==OP_THROW&&(p.state==BAD_CAPTURE||p.state==NEED_CAL||p.state==SENSOR_ERROR)){
                    remote_applied=p.request;printf("ERR,Controller capture failed: I2C=%u gaps=%u rail=%u\n",p.errors,p.missed,p.rail);
                }
            }
            //convert monotonic button counters into single menu/select events.
            if(p.menu_count!=remote_menu_seen){remote_menu_seen=p.menu_count;remote_select_seen=p.select_count;app_command(app.view==BOWLING_TUNING_VIEW?"BACK":"MENU");}
            else if(p.select_count!=remote_select_seen){remote_select_seen=p.select_count;remote_press=true;}
        }
    }
    //freeze stale input quickly; allow a longer grace period before declaring a disconnect.
    if(now-remote_seen>SPORTS_INPUT_STALE_US)remote_press=false;
    if(remote_connected&&now-remote_seen>SPORTS_LINK_TIMEOUT_US){
        remote_connected=false;remote_press=false;healthy=calibrated=false;source_request(OP_STOP);
        mutex_enter_blocking(&app_lock);app.wireless_connected=false;app.sensor_ok=false;app.is_calibrated=false;
        app.state=NEED_CAL;app.has_shot=false;if(app.collecting&&!app.collection_saving)collection_cancel();mutex_exit(&app_lock);
        puts("# Controller disconnected; throw cancelled. Waiting for reconnect.");
    }
    //recover from an unacknowledged command instead of leaving the UI waiting indefinitely.
    if(remote_connected&&!remote_acked&&now-remote_request_since>SPORTS_ACK_TIMEOUT_US){
        puts("ERR,Controller did not acknowledge command; cancelling and resynchronizing.");
        source_request(OP_STOP);
        mutex_enter_blocking(&app_lock);app.has_shot=false;app.state=NEED_CAL;mutex_exit(&app_lock);
    }
    source_service();
}

//input is usable only while recent; the broader connection grace period is tracked separately.
bool source_connected(void){return remote_connected&&time_us_64()-remote_seen<=SPORTS_INPUT_STALE_US;}
unsigned source_axis(unsigned channel){return channel==0?remote_packet.joy_x:remote_packet.joy_y;}
bool source_take_select(void){bool clicked=remote_press&&source_connected();remote_press=false;return clicked;}
void source_debug(void){
    radio_debug_print();
    printf("# TIMING physics_us=%llu input_fresh=%u\n",(unsigned long long)physics_last_us,source_connected());
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
    vga_debug_print();
#endif
    printf("# REMOTE connected=%u x=%lu y=%lu clicks=%lu holds=%lu imu=%u calibrated=%u\n",
           remote_connected,(unsigned long)remote_packet.joy_x,(unsigned long)remote_packet.joy_y,
           (unsigned long)remote_packet.select_count,(unsigned long)remote_packet.menu_count,healthy,calibrated);
}
