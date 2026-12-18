#define SPORTS_TEST_WIRELESS 1
void panic(const char *fmt,...);
#include "bowling_native.c"
#include "../src/wireless/ground_link.c"
static WirePacket queued,sent;
static bool queued_ready;
void panic(const char *fmt,...){(void)fmt;abort();}
bool radio_init(bool ground){(void)ground;return true;}
static unsigned polls,sends;
static bool advance_poll_time;
void radio_poll(void){polls++;if(advance_poll_time)mock_time+=1000;}
uint32_t radio_session(void){return 123;}
void radio_debug_print(void){}
bool radio_take(WirePacket *p){if(!queued_ready)return false;*p=queued;queued_ready=false;return true;}
void radio_send(const WirePacket *p){sent=*p;sends++;}
static void deliver(WirePacket *p,uint64_t now){queued=*p;queued_ready=true;mock_time=now;source_poll();}
int test_remote_toss(void){
    for(int view=BASKETBALL_VIEW;view<=CUP_PONG_VIEW;view++){
        memset(&app,0,sizeof(app));bowl_game_reset(&app.game);app.tuning=bowl_defaults();
        remote_connected=false;remote_session=0;remote_request=1;remote_send_at=0;remote_press=false;
        WirePacket p={0};p.magic=WIRE_MAGIC;p.version=WIRE_VERSION;p.kind=WIRE_STATUS;
        p.session=77;p.sequence=1;p.state=READY;p.healthy=p.calibrated=1;p.joy_x=p.joy_y=2048;
        deliver(&p,100000);p.target=123;p.request=remote_request;p.sequence++;deliver(&p,120000);
        app_command(view==BASKETBALL_VIEW?"2":"3");if(app.view==PLAYER_SETUP_VIEW)app_command("");app_command("THROW");
        if(app.view!=view||remote_operation!=OP_THROW||app.state!=RECORDING)return 1;
        p.request=remote_request;p.state=PLAYING;p.shot.power=.5f;p.shot.label=1;
        p.sequence++;deliver(&p,200000);
        const TossGame *g=view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
        if(g->attempts!=1||g->score!=(view==BASKETBALL_VIEW?2u:1u)||app.game.ball||app.game.frame)return 2;
        TossGame saved=*g;uint64_t started=app.animation_start;
        p.sequence++;deliver(&p,240000);
        if(memcmp(g,&saved,sizeof(saved))||started!=app.animation_start)return 3;
        app_command("THROW");if(app.state!=PLAYING)return 4;
        app_command("MENU");app_command(view==BASKETBALL_VIEW?"3":"2");if(app.view==PLAYER_SETUP_VIEW)app_command("");
        p.sequence++;deliver(&p,260000);
        const TossGame *other=view==BASKETBALL_VIEW?&app.cup_pong:&app.basketball;
        if(other->attempts||app.has_shot||memcmp(g,&saved,sizeof(saved)))return 5;
        app_command("THROW");app_command("MENU");
        p.request=remote_request;p.sequence++;deliver(&p,280000);
        if(app.has_shot||app.view!=HOME_VIEW)return 6; // cancelled request cannot score
    }
    return 0;
}
int test_remote(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();app.view=HOME_VIEW;
    remote_connected=false;remote_session=0;remote_request=1;remote_send_at=0;remote_press=false;
    WirePacket p={0};p.magic=WIRE_MAGIC;p.version=WIRE_VERSION;p.kind=WIRE_STATUS;
    p.session=77;p.sequence=1;p.state=READY;p.healthy=p.calibrated=1;p.joy_x=p.joy_y=2048;
    deliver(&p,100000);if(!remote_connected||sent.operation!=OP_STOP||sent.target!=77)return 1;
    p.target=123;p.request=remote_request;p.sequence++;deliver(&p,120000);
    if(app.state!=READY)return 2;
    // The remote joystick reaches the original spatial navigation code.
    p.joy_x=0;p.sequence++;deliver(&p,140000);update_joystick(mock_time);
    if(app.menu_index!=1||app.tuning.start_x!=0)return 3;
    p.joy_x=2048;p.select_count++;p.sequence++;deliver(&p,160000);update_joystick(mock_time);
    if(app.view!=PLAYER_SETUP_VIEW)return 4;
    app_command("");
    p.sequence++;deliver(&p,180000);update_joystick(mock_time);
    if(app.view!=BASKETBALL_VIEW)return 5; // repeated button count does not click again
    app_command("MENU");app_command("1");if(app.view==PLAYER_SETUP_VIEW)app_command("");app_command("THROW");
    uint32_t requested=remote_request;
    if(remote_operation!=OP_THROW||app.state!=RECORDING)return 6;
    p.state=PLAYING;p.shot.power=.5f;p.shot.hook=0;p.shot.label=1;
    p.request=requested-1;p.sequence++;deliver(&p,200000);
    if(app.has_shot)return 7; // stale result must not bowling_replay
    p.request=requested;p.sequence++;deliver(&p,220000);
    if(!app.has_shot||app.path.pin!=0)return 8;
    BowlGame score=app.game;
    uint64_t animation=app.animation_start;
    p.sequence++;deliver(&p,240000);if(app.animation_start!=animation||memcmp(&score,&app.game,sizeof(score)))return 9;
    p.sequence--;p.state=READY;deliver(&p,260000);if(app.state!=PLAYING)return 10;
    // Hold-menu cancels a capture through the same app_command path.
    app.path.duration=0; // completed animation permits the next roll
    app_command("THROW");p.sequence+=2;p.menu_count++;deliver(&p,280000);
    if(app.view!=HOME_VIEW||remote_operation!=OP_STOP)return 11;
    mock_time=1400000;source_poll();
    if(!remote_connected||source_connected()||!healthy)return 16; // temporary gap: retain session, freeze input
    mock_time=4400000;source_poll();if(remote_connected||app.has_shot||healthy)return 12;
    p.session=88;p.sequence=1;p.select_count=100;p.menu_count=100;deliver(&p,4500000);
    if(!remote_connected||remote_press||remote_operation!=OP_STOP)return 13;
    // Calibration acknowledgement/completion is asynchronous.
    app_command("MENU");app_command("1");if(app.view==PLAYER_SETUP_VIEW)app_command("");app_command("CAL");
    p.target=123;p.request=remote_request;p.sequence++;p.state=CALIBRATING;p.calibrated=0;
    deliver(&p,4520000);if(app.state!=CALIBRATING||!remote_acked)return 14;
    p.sequence++;p.state=READY;p.calibrated=1;deliver(&p,4540000);
    if(app.state!=READY||!calibrated||remote_applied!=p.request)return 15;
    return 0;
}
int test_remote_joystick_without_imu(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();app.view=HOME_VIEW;
    remote_connected=false;remote_session=0;remote_request=1;remote_send_at=0;remote_press=false;
    app_input_init(0);
    WirePacket p={0};p.magic=WIRE_MAGIC;p.version=WIRE_VERSION;p.kind=WIRE_STATUS;
    p.session=99;p.state=SENSOR_ERROR;p.joy_x=p.joy_y=2048;
    uint64_t now=2000000;
    deliver(&p,now);update_joystick(now);
    // Missing IMU must not gate menu input. Exercise all four directions.
    const unsigned moves[][3]={
        {0,2048,1},{2048,2048,1},{4095,2048,0},{2048,2048,0},
        {2048,4095,3},{2048,2048,3},{2048,0,0},{2200,1900,0}
    };
    for(unsigned i=0;i<sizeof(moves)/sizeof(moves[0]);i++){
        p.joy_x=moves[i][0];p.joy_y=moves[i][1];p.sequence++;
        now+=20000;deliver(&p,now);update_joystick(now);
        if(app.menu_index!=moves[i][2]||healthy)return (int)i+1;
    }
    p.select_count++;p.sequence++;now+=20000;deliver(&p,now);update_joystick(now);
    if(app.view!=PLAYER_SETUP_VIEW)return 10;app_command("");
    if(app.view!=BOWLING_VIEW||app.state!=SENSOR_ERROR)return 10;
    // A duplicate count must not perform a second selection.
    p.sequence++;now+=20000;deliver(&p,now);update_joystick(now);
    if(remote_press)return 11;
    app_command("MENU");unsigned selection=app.menu_index;
    mock_time=now+SPORTS_LINK_TIMEOUT_US+1;source_poll();update_joystick(mock_time);
    if(remote_connected||app.menu_index!=selection)return 12;
    // Old axis data must not navigate after disconnect.
    remote_packet.joy_x=4095;
    update_joystick(mock_time+20000);
    if(app.menu_index!=selection)return 13;
    return 0;
}

int test_remote_match(void){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);app.tuning=bowl_defaults();app.view=HOME_VIEW;
    remote_connected=false;remote_session=0;remote_request=1;remote_send_at=0;remote_press=false;
    WirePacket p={0};p.session=111;p.healthy=p.calibrated=1;p.state=READY;p.joy_x=p.joy_y=2048;
    uint64_t now=100000;p.sequence=1;deliver(&p,now);
    p.target=123;p.request=remote_request;p.sequence++;deliver(&p,now+=20000);app_command("1");if(app.view==PLAYER_SETUP_VIEW)app_command("");
    mock_time+=100000;source_poll();if(sent.phase!=1)return 20;
    app.tuning.start_x=.4f;app.tuning.aim_deg=2; // repeatable pocket strike, not a center-hit shortcut
    for(int i=0;i<12;i++){
        p.shot.hook=-.9f;app_command("THROW");if(app.state!=RECORDING)return 1;
        p.state=PLAYING;p.shot.power=.5f;p.shot.label=1;p.request=remote_request;p.sequence++;
        deliver(&p,now+=20000);
        if(app.path.knocked!=10)return 2;
        BowlGame saved=app.game;p.sequence++;deliver(&p,now+=20000);
        if(memcmp(&saved,&app.game,sizeof(saved)))return 3;
        app.path.duration=0; // advance past playback without waiting in a host test
        if(i==0){
            app_command("THROW");p.state=BAD_CAPTURE;p.request=remote_request;p.sequence++;
            deliver(&p,now+=20000);
            if(memcmp(&saved,&app.game,sizeof(saved)))return 4;
        }
    }
    if(!app.game.over||app.game.total!=300)return 5;
    app_command("THROW");
    if(app.game.over||app.game.total||remote_operation!=OP_STOP)return 6;
    return 0;
}

int test_physics_network_service(void){
    static BowlPath baseline,serviced;
    BowlThrow shot={0};shot.power=.5f;BowlTuning tuning=bowl_defaults();
    bowl_set_service_hook(NULL);bowl_simulate(&shot,&tuning,42,&baseline);
    remote_session=77;remote_send_at=0;mock_time=1000000;polls=sends=0;
    advance_poll_time=true;bowl_set_service_hook(source_service);
    bowl_simulate(&shot,&tuning,42,&serviced);
    advance_poll_time=false;
    if(memcmp(&baseline,&serviced,sizeof(baseline)))return 1;
    if(polls<180||sends<2)return 2; // trajectory AND full pin simulation service the transport
    return 0;
}
int test_short_gap_recovery(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();app.view=HOME_VIEW;
    remote_connected=false;remote_session=0;remote_request=1;remote_send_at=0;
    WirePacket p={0};p.session=200;p.sequence=1;p.state=READY;p.healthy=p.calibrated=1;
    p.joy_x=0;p.joy_y=2048;deliver(&p,1000000);
    p.target=123;p.request=remote_request;p.sequence++;deliver(&p,1020000);
    unsigned request=remote_request;
    mock_time=2020000;source_poll();
    if(!remote_connected||source_connected()||!calibrated||remote_request!=request)return 1;
    p.sequence++;deliver(&p,2040000);
    if(!source_connected()||remote_request!=request||!calibrated)return 2;
    return 0;
}

int test_remote_tuning(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();bowl_game_reset(&app.game);
    remote_connected=false;remote_session=0;remote_send_at=0;remote_press=false;
    WirePacket p={0};p.session=77;p.sequence=1;p.state=READY;p.healthy=p.calibrated=1;p.joy_x=p.joy_y=2048;
    deliver(&p,100000);p.target=123;p.request=remote_request;p.sequence++;deliver(&p,120000);
    BowlGame saved=app.game;app_command("TUNE");app_command("THROW");
    p.request=remote_request;p.state=PLAYING;p.shot.power=.5f;p.shot.hook=.5f;p.sequence++;deliver(&p,140000);
    if(!app.has_shot||memcmp(&saved,&app.game,sizeof(saved)))return 1;
    app_command("SET hook_gain 2");BowlPath tuned=app.path;
    p.sequence++;deliver(&p,160000);
    if(memcmp(&tuned,&app.path,sizeof(tuned))||memcmp(&saved,&app.game,sizeof(saved)))return 2;
    p.menu_count++;p.sequence++;deliver(&p,180000);
    if(app.view!=SETTINGS_VIEW||app.has_shot||remote_operation!=OP_STOP)return 3;
    p.sequence++;deliver(&p,200000);
    if(app.has_shot||memcmp(&saved,&app.game,sizeof(saved)))return 4;
    return 0;
}

int test_collection_transfer(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();bowl_game_reset(&app.game);
    remote_connected=false;remote_session=0;remote_send_at=0;remote_press=false;
    WirePacket p={0};p.session=77;p.sequence=1;p.state=READY;p.healthy=p.calibrated=1;p.joy_x=p.joy_y=2048;
    deliver(&p,100000);p.target=123;p.request=remote_request;p.sequence++;deliver(&p,120000);
    app_command("COLLECT");if(!app.collecting||app.collection_requested!=0)return 1;
    BowlGame saved=app.game;app_command("THROW");p.request=remote_request;p.state=PLAYING;
    p.shot.power=.5f;p.shot.hook=.2f;p.raw_total=160;p.raw_count=8;
    for(unsigned block=0;block<20;block++){
        p.raw_start=block*8;for(unsigned j=0;j<8;j++){p.raw[j].elapsed_us=(block*8+j)*10000;p.raw[j].a[2]=9.8f;}
        p.sequence++;deliver(&p,140000+block*20000);
    }
    if(!app.collection_review||app.collection_raw!=160||memcmp(&saved,&app.game,sizeof(saved)))return 2;
    app_command("SET friction 0.13");if(fabsf(app.tuning.friction-.13f)>1e-6f)return 3;
    BowlThrow prediction=app.collection_prediction;BowlPath previous=app.path;
    app.collection_row=4;collection_adjust(1);
    if(app.tuning.aim_deg!=.25f||memcmp(&previous,&app.path,sizeof(previous))==0||memcmp(&prediction,&app.collection_prediction,sizeof(prediction)))return 10;
    for(unsigned row=3;row<COLLECTION_SAVE;row++){
        app.collection_row=row;collection_adjust(1);
    }
    if(app.tuning.start_x<=0||app.tuning.speed_gain<=1||app.tuning.hook_gain<=1||app.tuning.hook_start<=9.0f||app.tuning.randomness<=0)return 11;
    app.collection_row=1;collection_adjust(1);if(app.target_power<.54f||app.collection_prediction.power!=.5f)return 4;
    app.collection_row=COLLECTION_SAVE;collection_select();if(!app.collection_saving||collection_total()!=0)return 5;
    char ack[100];snprintf(ack,sizeof(ack),"COLLECT_SAVED %08x-%08x-%08x",p.target,p.session,p.request);
    app_command(ack);if(collection_total()!=1||app.collection_review||app.collection_requested!=1)return 6;
    app_command(ack);if(collection_total()!=1)return 7;
    p.sequence++;deliver(&p,600000);if(app.collection_review)return 8; // late duplicate never resurrects review
    app_command("BACK");if(app.collecting||app.view!=SETTINGS_VIEW||memcmp(&saved,&app.game,sizeof(saved)))return 9;
    return 0;
}

int test_remote_multiplayer(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();
    remote_connected=false;remote_session=0;remote_send_at=0;remote_press=false;
    WirePacket p={0};p.session=77;p.sequence=1;p.state=READY;p.healthy=p.calibrated=1;p.joy_x=p.joy_y=2048;
    deliver(&p,100000);p.target=123;p.request=remote_request;p.sequence++;deliver(&p,120000);
    app_command("2");app_command("2");app_command("");
    if(app.view!=BASKETBALL_VIEW||game_players(&app)->count!=2)return 1;
    app_command("THROW");p.request=remote_request;p.state=PLAYING;p.shot.power=.5f;p.sequence++;deliver(&p,140000);
    if(app.basketball.attempts!=1||game_players(&app)->current!=0)return 2;
    mock_time=app.animation_start+(uint64_t)(app.toss.duration*1e6f)+10000;game_update_turn();
    if(game_players(&app)->current!=1||app.basketball.attempts)return 3;
    p.sequence++;deliver(&p,mock_time+20000);
    if(app.basketball.attempts||game_players(&app)->current!=1)return 4;
    if(app.multiplayer[1].toss[0].score!=2)return 5;
    return 0;
}
