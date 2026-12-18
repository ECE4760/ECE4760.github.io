/* Desktop test adapter. Runs the actual firmware draw function into a pixel buffer.
 * Pico APIs are stubbed; it cannot verify physical VGA timing or hardware I/O.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "app/app.h"
#include "app/input.h"
#include "app/input_source.h"
#include "games/bowling/view.h"
#include "games/bowling/session.h"
#include "games/bowling/collection.h"
#include "games/session.h"
#include "games/basketball/view.h"
#include "games/cup_pong/view.h"
#include "ui/draw.h"
#include "drivers/imu/imu.h"
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "pico/multicore.h"
#include "hardware/adc.h"
#include "../src/drivers/vga/font_glcd.c"
#include "../src/drivers/vga/font_Arial_round_16x24.h"
static unsigned char pixels[640*480];
static jmp_buf draw_done;
static int frames;
static int frame_limit=1;
static bool render_timing_test,render_change;
static unsigned render_capture_mode;
static unsigned frame_clears;
static unsigned pin_writes;
static bool render_aim;
static bool render_ui;
static unsigned render_ui_mismatch;
static uint64_t ui_expected[60];
static uint64_t frame_hash(void);
static void change_ui(unsigned frame){
    if(app.view==HOME_VIEW)app.menu_index=(frame/3)%5;
    else if(app.view==SETTINGS_VIEW)app.settings_index=frame%2;
    else if(app.view==PLAYER_SETUP_VIEW)app.player_choice=1+frame%5;
    else if(app.view==BOWLING_TUNING_VIEW){
        if(app.collection_review){
            app.collection_row=frame%COLLECTION_ROWS;
            app.collection_label=frame%5;app.collection_saving=frame%2;
        }else app.tuning_index=frame%8;
    }else{
        TossGame *g=app.view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
        // Include small overlapping moves, large jumps and both depth extremes.
        g->aim_x=frame<20?-.1f+frame*.01f:frame%3==0?-1:frame%3==1?1:(int)(frame%21)/10.0f-1;
        g->aim_y=frame<20?.5f+frame*.001f:(frame%11)/10.0f;
    }
}
static unsigned scene_draws;
static unsigned toss_scene_draws;
static uint64_t mock_time;
static unsigned bounds_errors;
static bool calibration_ok;
static uint16_t mock_adc=2048, mock_y=2048;
static unsigned mock_channel;
static bool mock_sw=true;
static bool button_raw,button_stable;
static uint64_t button_changed;
static void update_joystick(uint64_t now){mock_time=now;app_update_input(now);}
void gpio_init(unsigned p){(void)p;}
void gpio_set_dir(unsigned p,bool out){(void)p;(void)out;}
void gpio_pull_up(unsigned p){(void)p;}
bool gpio_get(unsigned p){(void)p;return mock_sw;}
void adc_init(void){} void adc_gpio_init(unsigned gpio){(void)gpio;}
void adc_select_input(unsigned input){mock_channel=input;}
uint16_t adc_read(void){return mock_channel==0?mock_adc:mock_y;}
float test_joystick(unsigned raw,int state,float start,unsigned ticks){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);app.view=BOWLING_VIEW;app.state=state;app.tuning=bowl_defaults();
    app.tuning.start_x=start;mock_adc=(uint16_t)raw;app_input_init(0);
    for(unsigned i=1;i<=ticks;i++)update_joystick(i*10000ull);
    return app.tuning.start_x;
}
uint64_t time_us_64(void){return mock_time;}
void stdio_init_all(void){} void stdio_flush(void){fflush(stdout);}
void sleep_us(uint64_t us){mock_time+=us;} void tight_loop_contents(void){}
int getchar_timeout_us(uint32_t us){(void)us;return PICO_ERROR_TIMEOUT;}
bool stdio_usb_connected(void){return false;}
void multicore_launch_core1(void(*entry)(void)){(void)entry;}
void mutex_init(mutex_t*m){(void)m;} void mutex_enter_blocking(mutex_t*m){(void)m;} void mutex_exit(mutex_t*m){(void)m;}
bool set_sys_clock_khz(unsigned khz,bool required){(void)khz;(void)required;return true;}
bool imu_init(void){return false;} bool imu_read(ImuReading*r){(void)r;return false;}
bool imu_calibrate(ImuBias*b){memset(b,0,sizeof(*b));return calibration_ok;}
const char *imu_calibration_report(void){return "test";}
void initVGA(void){}
int draw_start_signal(void){
    if(render_ui&&frames&&frame_hash()!=ui_expected[frames-1])render_ui_mismatch=frames;
    if(frames++>=frame_limit)longjmp(draw_done,1);
    if(render_timing_test){
        mock_time+=33334;
        if(render_ui&&frames>1)change_ui(frames);
        if(render_capture_mode&&frames>1){
            if(frames==2)pin_writes=0;
            if(render_capture_mode==2){
                app.collection_raw=app.collection_raw+8>300?300:app.collection_raw+8;
            }else{
                app.samples+=4;
                if(frames==20){app.state=COUNTDOWN;app.countdown=2;}
                if(frames==25)app.countdown=1;
                if(frames==30){app.state=RECORDING;app.phase=0;}
                if(frames==35)app.phase=1;
                if(frames==40){app.errors++;app.missed++;app.rail++;}
                if(frames==50){app.state=COUNTDOWN;app.countdown=1;}
            }
        }
        if(render_change&&frames==3)app.tuning_index++;
        if(render_aim&&frames>1){
            if(frames==2)pin_writes=0;
            app.tuning.start_x=frames%2?.6f:-.6f;
        }
    }
    return 1;
}
void drawPixel(short x,short y,char color){
    if(x>=240&&x<400&&y>=124&&y<168)pin_writes++;
    if(x>=0&&x<640&&y>=0&&y<480)pixels[y*640+x]=(unsigned char)color;else bounds_errors++;
}
short readPixel(short x,short y){if(x>=0&&x<640&&y>=0&&y<480)return pixels[y*640+x];bounds_errors++;return 0;}
void drawHLine(int x,int y,int w,char c){for(int i=0;i<w;i++)drawPixel(x+i,y,c);}
void drawVLine(short x,short y,short h,char c){for(int i=0;i<h;i++)drawPixel(x,y+i,c);}
void drawRect(short x,short y,short w,short h,char c){drawHLine(x,y,w,c);drawHLine(x,y+h-1,w,c);drawVLine(x,y,h,c);drawVLine(x+w-1,y,h,c);}
void clearLowFrame(short top,short c){frame_clears++;for(int y=top;y<480;y++)drawHLine(0,y,640,c);}
void fillCircle(short x,short y,short r,char c){for(int dy=-r;dy<=r;dy++)for(int dx=-r;dx<=r;dx++)if(dx*dx+dy*dy<=r*r)drawPixel(x+dx,y+dy,c);}
void drawLine(short x0,short y0,short x1,short y1,char c){
    bool steep=abs(y1-y0)>abs(x1-x0);
    if(steep){short t=x0;x0=y0;y0=t;t=x1;x1=y1;y1=t;}
    if(x0>x1){short t=x0;x0=x1;x1=t;t=y0;y0=y1;y1=t;}
    int dx=x1-x0,dy=abs(y1-y0),err=dx/2,step=y0<y1?1:-1;
    for(;x0<=x1;x0++){
        if(steep)drawPixel(y0,x0,c);else drawPixel(x0,y0,c);
        err-=dy;if(err<0){y0+=step;err+=dx;}
    }
}
int drawTextGLCD(short x,short y,char *s,char c,char bg){
    int start=x;
    for(;*s;s++,x+=6)for(int col=0;col<6;col++)for(int row=0;row<8;row++){
        unsigned char bits=col<5?font[(unsigned char)*s*5+col]:0;
        drawPixel(x+col,y+row,(bits&(1u<<row))?c:bg);
    }
    return x-start;
}
unsigned char *test_render(const BowlThrow *shot,const BowlTuning *tuning,unsigned seed,float seconds){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);app.view=BOWLING_VIEW;app.state=PLAYING;app.tuning=*tuning;app.shot=*shot;app.has_shot=true;app.samples=300;
    shot_seed=seed;bowling_finish_throw();app.animation_start=0;mock_time=(uint64_t)(seconds*1000000);frames=0;
    if(!setjmp(draw_done))app_render_loop();
    return pixels;
}

void fillRect(short x,short y,short w,short h,char c){
    if(x==16&&y==124&&w==609&&h==306)scene_draws++;
    if(x==24&&y==88&&w==592&&h==347)toss_scene_draws++;
    for(int i=0;i<h;i++)drawHLine(x,y+i,w,c);
}
void drawCircle(short x,short y,short r,char c){
    // Same midpoint algorithm used by the VGA library.
    int f=1-r,dx=1,dy=-2*r,a=0,b=r;
    drawPixel(x,y+r,c);drawPixel(x,y-r,c);drawPixel(x+r,y,c);drawPixel(x-r,y,c);
    while(a<b){
        if(f>=0){b--;dy+=2;f+=dy;}a++;dx+=2;f+=dx;
        drawPixel(x+a,y+b,c);drawPixel(x-a,y+b,c);drawPixel(x+a,y-b,c);drawPixel(x-a,y-b,c);
        drawPixel(x+b,y+a,c);drawPixel(x-b,y+a,c);drawPixel(x+b,y-a,c);drawPixel(x-b,y-a,c);
    }
}
int drawTextArial24(short x,short y,char *s,char c,char bg){
    int start=x;
    for(;*s;s++,x+=16)for(int row=0;row<24;row++)for(int col=0;col<16;col++){
        unsigned char bits=Arial_round_16x24[((unsigned char)*s-32)*48+row*2+col/8];
        drawPixel(x+col,y+row,(bits&(1u<<(7-col%8)))?c:bg);
    }
    return x-start;
}
unsigned char *test_ui(int view,int state,unsigned selection,float seconds){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);app.view=view;app.state=state;app.menu_index=selection;
    app.sensor_ok=state!=SENSOR_ERROR;app.is_calibrated=state!=NEED_CAL&&state!=CALIBRATING;app.wireless_connected=selection!=20;app.tuning=bowl_defaults();app.countdown=3;app.phase=selection;
    if(toss_view(app.view)){toss_game_reset(&app.basketball);toss_game_reset(&app.cup_pong);}
    if(view==BOWLING_TUNING_VIEW&&selection>=3&&selection<20){app.collecting=true;app.collection_requested=3;}
    if(view==PLAYER_SETUP_VIEW){app.selected_game=BOWLING_VIEW;app.player_choice=selection?selection:1;}
    if(view==RESULTS_VIEW){
        app.selected_game=BOWLING_VIEW;MultiplayerGame *m=&app.multiplayer[0];m->count=5;m->initialized=m->finished=true;
        for(unsigned i=0;i<5;i++)m->bowling[i].total=i==2?180:120+i*5;
    }
    if((selection==15||selection==16)&&game_view(view)){
        app.selected_game=view;game_start_players(selection==16?2:5);
        MultiplayerGame *m=&app.multiplayer[view==BOWLING_VIEW?0:view==BASKETBALL_VIEW?1:2];
        for(unsigned i=0;i<m->count;i++){
            if(view==BOWLING_VIEW){
                for(unsigned f=0;f<i+3;f++)bowl_game_record(&m->bowling[i],BOWL_FULL_RACK);
                bowl_game_record(&m->bowling[i],0x7fu);bowl_game_record(&m->bowling[i],0x180u);
            }else{
                m->toss[i].attempts=i+1;m->toss[i].score=(i+1)*(view==BASKETBALL_VIEW?2:1);
                if(view==CUP_PONG_VIEW)m->toss[i].cups&=~((1u<<(i+1))-1);
            }
        }
        m->current=selection==16?1:0;
        if(view==BOWLING_VIEW)app.game=m->bowling[m->current];
        else if(view==BASKETBALL_VIEW)app.basketball=m->toss[m->current];
        else app.cup_pong=m->toss[m->current];
    }
    if(state==PLAYING){
        app.has_shot=true;app.shot.power=.5f;app.shot.hook=.35f;
        if(toss_view(app.view)){
            app.shot.hook=0;
            TossGame *g=app.view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
            if(selection==9)g->aim_x=1;
            if(selection==10){
                if(app.view==BASKETBALL_VIEW)g->attempts=9;
                else {g->cups=1u<<9;g->score=9;}
            }
            if(selection==11){g->attempts=app.view==BASKETBALL_VIEW?9:19;app.shot.power=0;}
        }
        shot_seed=42;game_finish_throw();app.animation_start=0;app.samples=300;
    }
    if(app.collecting&&app.has_shot){collection_result();app.collection_raw=300;app.collection_saving=selection==5;app.collection_row=selection==6?4:selection==7?COLLECTION_SAVE:selection==8?COLLECTION_SKIP:0;}
    mock_time=(uint64_t)(seconds*1000000);bounds_errors=0;frames=0;
    if(!setjmp(draw_done))app_render_loop();return pixels;
}
unsigned test_bounds_errors(void){return bounds_errors;}
unsigned test_render_redraws(int view,bool change){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);
    app.view=view;app.state=PLAYING;app.tuning=bowl_defaults();
    app.has_shot=true;app.path.count=1;app.path.duration=1;
    app.path.pin=-1;app.path.standing=BOWL_FULL_RACK;
    mock_time=0;frames=0;frame_clears=0;scene_draws=0;frame_limit=60;
    render_timing_test=true;render_change=change;
    if(!setjmp(draw_done))app_render_loop();
    render_timing_test=false;render_change=false;frame_limit=1;
    return frame_clears;
}
unsigned test_render_scene_draws(void){return scene_draws;}
int test_aiming_preserves_alley(void){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);
    app.view=BOWLING_VIEW;app.state=READY;app.tuning=bowl_defaults();
    mock_time=0;frames=0;frame_clears=0;scene_draws=0;frame_limit=60;
    render_timing_test=true;render_change=false;render_aim=true;
    if(!setjmp(draw_done))app_render_loop();
    render_timing_test=false;render_aim=false;frame_limit=1;
    if(frame_clears!=1||scene_draws!=1)return 1;
    return pin_writes?2:0;
}
static uint64_t frame_hash(void){
    uint64_t h=1469598103934665603ull;
    for(unsigned i=0;i<sizeof(pixels);i++){h^=pixels[i];h*=1099511628211ull;}
    return h;
}
int test_ui_updates_preserve_scene(int view,int variant){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);
    toss_game_reset(&app.basketball);toss_game_reset(&app.cup_pong);
    app.view=view;app.state=READY;app.tuning=bowl_defaults();app.player_choice=1;
    app.sensor_ok=app.is_calibrated=app.wireless_connected=true;
    if(variant){
        app.state=PLAYING;app.has_shot=true;
        if(view==BOWLING_TUNING_VIEW){
            app.collecting=app.collection_review=true;app.collection_counts[0]=4;
            app.path.count=1;app.path.duration=1;
        }else{
            app.shot=(BowlThrow){.power=.5f};game_finish_throw();app.animation_start=0;
        }
    }
    AppState initial=app;
    mock_time=100000000;frame_limit=1;
    for(unsigned i=1;i<=60;i++){
        if(i>1)change_ui(i);
        mock_time+=33334;frames=0;
        if(!setjmp(draw_done))app_render_loop();
        ui_expected[i-1]=frame_hash();
    }
    app=initial;mock_time=100000000;frames=0;frame_limit=60;
    frame_clears=scene_draws=toss_scene_draws=bounds_errors=render_ui_mismatch=0;
    render_timing_test=render_ui=true;
    if(!setjmp(draw_done))app_render_loop();
    render_timing_test=render_ui=false;frame_limit=1;
    if(render_ui_mismatch)return 100+render_ui_mismatch;
    if(bounds_errors)return 2;
    if(frame_clears!=1)return 3;
    if((view==BASKETBALL_VIEW||view==CUP_PONG_VIEW)&&toss_scene_draws!=1)return 4;
    return 0;
}
int test_capture_text_updates_preserve_scene(int view,bool raw_review){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);
    toss_game_reset(&app.basketball);toss_game_reset(&app.cup_pong);
    app.view=view;app.state=RECORDING;app.phase=1;app.tuning=bowl_defaults();
    app.sensor_ok=app.is_calibrated=app.wireless_connected=true;
    if(raw_review){
        app.collecting=app.collection_review=app.has_shot=true;
        app.state=PLAYING;app.path.count=1;app.path.duration=2;
    }
    mock_time=0;frames=0;frame_clears=scene_draws=toss_scene_draws=0;frame_limit=60;
    render_change=render_aim=false;render_timing_test=true;render_capture_mode=raw_review?2:1;
    if(!setjmp(draw_done))app_render_loop();
    render_timing_test=false;render_capture_mode=0;frame_limit=1;
    if(frame_clears!=1||pin_writes)return 1;
    if(view==BOWLING_VIEW&&scene_draws!=1)return 2;
    if((view==BASKETBALL_VIEW||view==CUP_PONG_VIEW)&&toss_scene_draws!=1)return 3;
    uint64_t expected=frame_hash();frames=0;
    if(!setjmp(draw_done))app_render_loop();
    return expected==frame_hash()?0:4; // final live text matches a fresh full draw
}
int test_bowling_incremental_frames(void){
    enum { STEPS=80 };
    uint64_t expected[STEPS];
    for(int scene=0;scene<7;scene++){
        memset(&app,0,sizeof(app));bowl_game_reset(&app.game);
        app.view=BOWLING_VIEW;app.state=PLAYING;app.tuning=bowl_defaults();
        app.shot=(BowlThrow){.power=.5f};app.has_shot=true;
        if(scene==1)app.shot.hook=.6f;
        if(scene==2)app.shot.hook=-.6f;
        if(scene==3){app.tuning.start_x=BOWL_START_LIMIT;app.tuning.aim_deg=10;}
        if(scene==4){app.shot.power=0;app.tuning.friction=1;}
        if(scene==5)bowl_game_record(&app.game,BOWL_FULL_RACK&~((1u<<6)|(1u<<9)));
        if(scene==6){app.has_shot=false;app.state=READY;}
        if(app.has_shot)bowling_finish_throw();
        app.animation_start=0;AppState captured=app;
        for(int i=0;i<STEPS;i++){
            mock_time=(uint64_t)(captured.path.duration*i/STEPS*1e6f);
            if(scene==6)app.tuning.start_x=BOWL_START_LIMIT*sinf(i*.3f);
            draw_bowling(&app);expected[i]=frame_hash();
        }
        app=captured;mock_time=0;draw_bowling(&app);bounds_errors=0;
        for(int i=1;i<STEPS;i++){
            mock_time=(uint64_t)(captured.path.duration*i/STEPS*1e6f);
            if(scene==6)app.tuning.start_x=BOWL_START_LIMIT*sinf(i*.3f);
            draw_bowling_animation(&app);
            if(frame_hash()!=expected[i])return (scene+1)*100+i;
        }
        if(bounds_errors)return 1000+scene;
    }
    return 0;
}
int test_animation_matches_full_frame(void){
    BowlThrow shot={.power=.5f,.hook=.35f};BowlTuning tuning=bowl_defaults();
    unsigned char *expected=malloc(sizeof(pixels));if(!expected)return 1;
    test_render(&shot,&tuning,42,.7f);memcpy(expected,pixels,sizeof(pixels));
    test_render(&shot,&tuning,42,0);
    pin_writes=0;mock_time=700000;draw_bowling_animation(&app);
    int result=memcmp(expected,pixels,sizeof(pixels))!=0;
    free(expected);return result?1:pin_writes?2:0;
}
static bool overview_matches(unsigned standing){
    const int x[10]={538,525,551,512,538,564,499,525,551,577};
    const int y[10]={250,226,226,202,202,202,178,178,178,178};
    for(unsigned i=0;i<10;i++){
        // Standing pins have a red center in a white body; fallen pins leave
        // only a small black rack spot on the wood.
        unsigned char expected=standing&(1u<<i)?RED:BLACK;
        if(pixels[y[i]*640+x[i]]!=expected)return false;
        if((standing&(1u<<i))&&pixels[y[i]*640+x[i]+4]!=WHITE)return false;
    }
    return true;
}
int test_pin_overview_playback(void){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);app.before_roll=app.game;
    app.view=BOWLING_VIEW;app.state=PLAYING;app.has_shot=true;app.tuning=bowl_defaults();
    app.path.standing=BOWL_FULL_RACK;app.path.count=1;app.path.duration=2;app.path.pin_frames=2;
    app.path.pins[0].t=1;app.path.pins[0].down=1;
    app.path.pins[1].t=2;app.path.pins[1].down=1|(1u<<6)|(1u<<9);
    for(unsigned f=0;f<2;f++)for(int i=0;i<10;i++)
        bowl_pin(i,&app.path.pins[f].x[i],&app.path.pins[f].y[i]);
    bounds_errors=0;
    mock_time=500000;draw_bowling(&app);
    if(!overview_matches(BOWL_FULL_RACK))return 1; // never reveal future hits
    mock_time=1500000;draw_bowling_animation(&app);
    if(!overview_matches(BOWL_FULL_RACK&~1u))return 2;
    mock_time=3000000;draw_bowling(&app);
    if(!overview_matches(BOWL_FULL_RACK&~app.path.pins[1].down))return 3; // hold result, not next rack
    app.has_shot=false;app.game.standing=(1u<<6)|(1u<<9);draw_bowling(&app);
    if(!overview_matches(app.game.standing))return 4; // second-roll split
    app.has_shot=true;app.path.pin_frames=0;app.path.standing=app.game.standing;
    app.game.standing=BOWL_FULL_RACK;draw_bowling(&app);
    if(!overview_matches((1u<<6)|(1u<<9)))return 5; // missed sparse rack
    return bounds_errors?6:0;
}
int test_toss_animation_matches_full_frame(void){
    unsigned char *expected=malloc(sizeof(pixels));if(!expected)return 1;
    for(int view=BASKETBALL_VIEW;view<=CUP_PONG_VIEW;view++){
        test_ui(view,PLAYING,0,.25f);memcpy(expected,pixels,sizeof(pixels));
        test_ui(view,PLAYING,0,0);mock_time=250000;
        pin_writes=frame_clears=toss_scene_draws=0;
        if(view==BASKETBALL_VIEW)draw_basketball_game(&app,true);
        else draw_cup_pong_game(&app,true);
        if(memcmp(expected,pixels,sizeof(pixels))){free(expected);return view;}
        if(pin_writes||frame_clears||toss_scene_draws){free(expected);return 10+view;}
    }
    free(expected);return 0;
}
static void draw_toss_frame(int view,bool incremental){
    if(view==BASKETBALL_VIEW)draw_basketball_game(&app,incremental);
    else draw_cup_pong_game(&app,incremental);
}
int test_toss_incremental_frames(void){
    enum { STEPS=80,FRAMES=STEPS+2 };
    uint64_t expected[FRAMES];
    for(int view=BASKETBALL_VIEW;view<=CUP_PONG_VIEW;view++)for(int scene=0;scene<6;scene++){
        memset(&app,0,sizeof(app));app.view=view;app.state=PLAYING;app.has_shot=true;
        app.sensor_ok=app.is_calibrated=app.wireless_connected=true;
        toss_game_reset(&app.basketball);toss_game_reset(&app.cup_pong);
        TossGame *g=view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
        app.shot=(BowlThrow){.power=.5f};
        if(scene==1){app.shot.hook=1;g->aim_x=1;}
        if(scene==2)app.shot.power=0;
        if(scene==3){app.shot.power=1;g->aim_y=1;}
        if(scene==4){app.shot.power=.6f;g->aim_x=-.15f;g->aim_y=1;}
        if(scene==5){app.shot.hook=-.7f;g->cups=(1u<<0)|(1u<<9);g->aim_y=.5f;}
        game_finish_throw();app.animation_start=0;AppState captured=app;
        for(int i=0;i<FRAMES;i++){
            mock_time=(uint64_t)(captured.toss.duration*i/STEPS*1e6f);
            draw_toss_frame(view,false);expected[i]=frame_hash();
        }
        app=captured;mock_time=0;draw_toss_frame(view,false);bounds_errors=0;
        for(int i=1;i<FRAMES;i++){
            mock_time=(uint64_t)(captured.toss.duration*i/STEPS*1e6f);
            frame_clears=toss_scene_draws=0;
            draw_toss_frame(view,true);
            if(frame_hash()!=expected[i])return view*10000+scene*100+i;
            if(i<STEPS&&(frame_clears||toss_scene_draws))return 100000+view*100+scene;
        }
        if(bounds_errors)return 200000+view*100+scene;
    }
    return 0;
}
int test_toss_render_sweep(void){
    for(int view=BASKETBALL_VIEW;view<=CUP_PONG_VIEW;view++)
    for(int power=0;power<=1;power++)for(int hook=-1;hook<=1;hook+=2)
    for(int aim=-1;aim<=1;aim++)for(int depth=0;depth<=1;depth++){
        memset(&app,0,sizeof(app));app.view=view;app.has_shot=true;app.state=PLAYING;
        app.sensor_ok=app.is_calibrated=app.wireless_connected=true;
        toss_game_reset(&app.basketball);toss_game_reset(&app.cup_pong);
        TossGame *g=view==BASKETBALL_VIEW?&app.basketball:&app.cup_pong;
        g->aim_x=aim;g->aim_y=depth;
        app.shot=(BowlThrow){.power=power,.hook=hook};game_finish_throw();
        app.animation_start=0;bounds_errors=0;
        for(unsigned frame=0;frame<12;frame++){
            mock_time=(uint64_t)(app.toss.duration*frame/10*1e6f);
            if(view==BASKETBALL_VIEW)draw_basketball_game(&app,false);
            else draw_cup_pong_game(&app,false);
            if(bounds_errors)return view;
        }
    }
    return 0;
}
int test_toss_flow(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();bowl_game_reset(&app.game);
    BowlGame bowling=app.game;healthy=calibrated=calibration_ok=true;
    mock_time=1000000;mock_adc=mock_y=2048;mock_sw=true;button_raw=button_stable=false;
    app_command("2");if(app.view==PLAYER_SETUP_VIEW)app_command("");if(app.view!=BASKETBALL_VIEW||!app.basketball.initialized)return 1;
    app_command("CAL");if(app.view!=BASKETBALL_VIEW||app.state!=READY)return 2;
    app_command("");if(app.state!=RECORDING)return 3;
    app.has_shot=true;app.shot=(BowlThrow){.power=.5f};game_finish_throw();
    if(app.basketball.score!=2||app.basketball.attempts!=1||!app_playback_active())return 4;
    app_command("THROW");if(app.state!=PLAYING)return 5;
    app_input_init(mock_time);mock_adc=0;update_joystick(mock_time+20000);
    if(app.basketball.aim_x!=0)return 6; // no aim edits during flight
    mock_time=app.animation_start+(uint64_t)(app.toss.duration*1e6f)+1000;
    update_joystick(mock_time);if(app.basketball.aim_x<=0)return 7;
    app_command("MENU");app_command("3");if(app.view==PLAYER_SETUP_VIEW)app_command("");
    if(app.view!=CUP_PONG_VIEW||app.has_shot||app.cup_pong.cups!=1023)return 8;
    app_command("CAL");if(app.view!=CUP_PONG_VIEW)return 9;
    app_command("THROW");if(app.state!=RECORDING)return 10;
    app.has_shot=true;app.shot=(BowlThrow){.power=.5f};game_finish_throw();
    if(app.cup_pong.score!=1||app.cup_pong.cups==1023||app.toss.cup!=9)return 11;
    unsigned cups=app.cup_pong.cups;
    mock_time=app.animation_start+(uint64_t)(app.toss.duration*1e6f)+1000;
    app_command("SETTINGS");app_command("BACK");
    if(app.view!=CUP_PONG_VIEW||app.cup_pong.cups!=cups)return 12;
    app_command("MENU");app_command("2");if(app.view==PLAYER_SETUP_VIEW)app_command("");
    if(app.basketball.score!=2||app.has_shot)return 13;
    app_command("NEWGAME");if(app.view!=BASKETBALL_VIEW||app.basketball.attempts)return 14;
    for(unsigned i=0;i<10;i++){
        app.basketball.aim_x=0;app.has_shot=true;game_finish_throw();
    }
    if(!app.basketball.over||app.basketball.score!=20)return 15;
    app_command("");if(!app.basketball.over)return 16; // wait for final animation
    mock_time=app.animation_start+(uint64_t)(app.toss.duration*1e6f)+1000;
    app_command("");if(app.basketball.over||app.basketball.attempts)return 17;
    if(memcmp(&bowling,&app.game,sizeof(bowling)))return 18;
    return 0;
}
int test_navigation(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();healthy=true;calibrated=false;
    app_command("2");if(app.view==PLAYER_SETUP_VIEW)app_command("");if(app.view!=BASKETBALL_VIEW)return 1;
    app_command("MENU");app_command("w");if(app.menu_index!=0)return 2;
    app_command("");if(app.view!=PLAYER_SETUP_VIEW)return 3;app_command("");if(app.view!=BOWLING_VIEW||app.state!=NEED_CAL)return 3;
    calibration_ok=false;app_command("CAL");if(app.state!=NEED_CAL||app.is_calibrated)return 4;
    calibration_ok=true;app_command("cal");if(app.state!=READY||!app.is_calibrated)return 5;
    app_command("throw");if(app.state!=RECORDING)return 6;
    app_command("menu");if(app.view!=HOME_VIEW||app.state!=READY)return 7;
    app_command("1");if(app.view==PLAYER_SETUP_VIEW)app_command("");app_command("settings");app_command("set AIM_DEG 2");
    if(app.view!=SETTINGS_VIEW||app.tuning.aim_deg!=2)return 8;
    app_command("BACK");if(app.view!=BOWLING_VIEW)return 9;
    app_command("THROW");app_command("QUIT");if(app.view!=QUIT_VIEW||app.state!=READY)return 10;
    app_command("");if(app.view!=HOME_VIEW)return 11;
    app_command("4");app_command("BACK");if(app.view!=HOME_VIEW)return 12;
    return 0;
}

int test_joystick_menu(void){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);app.view=HOME_VIEW;app.state=NEED_CAL;
    app.tuning=bowl_defaults();app_input_init(0);button_changed=0;
    button_raw=button_stable=false;mock_sw=true;
    mock_adc=0;mock_y=2048;update_joystick(10000);
    if(app.menu_index!=1||app.tuning.start_x!=0)return 1;
    update_joystick(20000);if(app.menu_index!=1)return 2;
    mock_adc=2048;update_joystick(30000);
    mock_y=4095;update_joystick(40000);if(app.menu_index!=3)return 3;
    mock_y=2048;mock_sw=false;update_joystick(50000);
    mock_sw=true;update_joystick(60000); // bounce: no selection
    if(app.view!=HOME_VIEW)return 4;
    mock_sw=false;update_joystick(70000);update_joystick(100000);
    if(app.view!=SETTINGS_VIEW)return 5;
    update_joystick(200000);if(app.view!=SETTINGS_VIEW)return 6;
    mock_sw=true;update_joystick(210000);update_joystick(240000);
    app.settings_index=1;mock_sw=false;update_joystick(250000);update_joystick(280000);
    if(app.view!=HOME_VIEW)return 7;
    mock_sw=true;button_raw=button_stable=false;
    return 0;
}

int test_match_flow(void){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);
    app.tuning=bowl_defaults();app.view=BOWLING_VIEW;healthy=calibrated=true;
    app.selected_game=BOWLING_VIEW;game_start_players(1);
    mock_time=1000000;app.shot.power=.5f;app.has_shot=true;bowling_finish_throw();
    BowlGame saved=app.game;BowlPath path=app.path;
    app_command("REPLAY");app_command("SET aim_deg 3");
    if(memcmp(&saved,&app.game,sizeof(saved))||memcmp(&path,&app.path,sizeof(path)))return 1;
    app_command("THROW");if(app.state!=PLAYING)return 2;
    app_command("MENU");app_command("1");if(app.view==PLAYER_SETUP_VIEW)app_command("");if(memcmp(&saved,&app.game,sizeof(saved)))return 3;
    mock_time=app.animation_start+(uint64_t)(app.path.duration*1000000)+1000;
    app_command("THROW");if(app.state!=RECORDING)return 4;
    app_command("STOP");if(memcmp(&saved,&app.game,sizeof(saved)))return 5;
    app_command("NEWGAME");
    if(app.game.frame||app.game.ball||app.game.over||app.has_shot||app.game.standing!=1023)return 6;
    for(int i=0;i<12;i++)if(!bowl_game_record(&app.game,BOWL_FULL_RACK))return 7;
    if(!app.game.over||app.game.total!=300)return 8;
    app_command("");if(app.game.over||app.game.total||app.state!=READY)return 9;
    // A new valid roll must simulate only the remaining rack.
    bowl_game_record(&app.game,0xfeu);app.shot.power=.5f;app.shot.hook=0;app.has_shot=true;
    bowling_finish_throw();
    if(app.roll_rack!=0x301u||app.path.standing!=0x301u)return 10;
    if(app.game.frame!=1||app.game.ball!=0)return 11;
    return 0;
}

unsigned char *test_match_ui(int scenario){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);
    app.tuning=bowl_defaults();app.view=BOWLING_VIEW;app.state=READY;app.sensor_ok=app.is_calibrated=app.wireless_connected=true;
    if(scenario==0)bowl_game_record(&app.game,0xfu);
    else if(scenario==3)bowl_game_record(&app.game,BOWL_FULL_RACK&~((1u<<6)|(1u<<9)));
    else if(scenario==4){bowl_game_record(&app.game,0xfu);bowl_game_record(&app.game,0x70u);}
    else{
        for(int i=0;i<(scenario==2?12:10);i++)bowl_game_record(&app.game,BOWL_FULL_RACK);
        if(scenario==1)bowl_game_record(&app.game,0x7fu);
    }
    mock_time=0;bounds_errors=0;frames=0;
    if(!setjmp(draw_done))app_render_loop();return pixels;
}

#ifndef SPORTS_TEST_WIRELESS
bool source_connected(void){return true;}
unsigned source_axis(unsigned channel){return channel==0?mock_adc:mock_y;}
bool source_take_select(void){
    bool pressed=!mock_sw,select=false;
    if(pressed!=button_raw){button_raw=pressed;button_changed=mock_time;}
    if(mock_time-button_changed>=30000&&button_stable!=button_raw){button_stable=button_raw;select=button_stable;}
    return select;
}
void source_request(unsigned op){
    if(op==OP_CAL){
        calibrated=calibration_ok;app.is_calibrated=calibrated;
        app.state=calibrated?READY:NEED_CAL;
    }
}
void source_poll(void){}
void source_debug(void){}
#endif

int test_tuning_flow(void){
    memset(&app,0,sizeof(app));bowl_game_reset(&app.game);app.tuning=bowl_defaults();
    app.view=BOWLING_VIEW;app.state=READY;healthy=calibrated=true;
    bowl_game_record(&app.game,7);BowlGame saved=app.game;
    app_command("SETTINGS");app_command("");
    if(app.view!=BOWLING_TUNING_VIEW)return 1;
    app.shot.power=.5f;app.shot.hook=.4f;app.has_shot=true;shot_seed=42;
    bowling_finish_throw();
    if(memcmp(&saved,&app.game,sizeof(saved))||app.path.standing!=BOWL_FULL_RACK)return 2;
    BowlPath old=app.path;app_command("SET hook_gain 2");
    if(memcmp(&old,&app.path,sizeof(old))==0||memcmp(&saved,&app.game,sizeof(saved)))return 3;
    old=app.path;app_command("REPLAY");if(memcmp(&old,&app.path,sizeof(old)))return 4;
    app_input_init(0);mock_sw=true;button_raw=button_stable=false;mock_adc=2048;mock_y=4095;
    update_joystick(10000);if(app.tuning_index!=1)return 5;
    mock_y=2048;mock_adc=0;update_joystick(20000);
    if(app.tuning.aim_deg!=.25f||memcmp(&saved,&app.game,sizeof(saved)))return 6;
    app_command("THROW");if(app.state!=RECORDING)return 7;
    app_command("BACK");if(app.view!=SETTINGS_VIEW||app.has_shot)return 8;
    app_command("BACK");if(app.view!=BOWLING_VIEW||memcmp(&saved,&app.game,sizeof(saved)))return 9;
    return 0;
}

#include "controller/orientation.h"
int test_controller_orientation(void){
    BowlFeatures original,rotated;bowl_features_reset(&original);bowl_features_reset(&rotated);
    for(int i=0;i<200;i++){
        ImuReading a={0};
        a.a[0]=3*sinf(i*.07f);a.a[1]=4*cosf(i*.04f);a.a[2]=12+sinf(i*.03f);
        a.g[0]=2*sinf(i*.03f);a.g[1]=3*cosf(i*.05f);a.g[2]=sinf(i*.06f);
        ImuReading b=a;b.a[0]*=-1;b.a[1]*=-1;b.g[0]*=-1;b.g[1]*=-1;
        controller_to_training_frame(&b);
        if(memcmp(&a,&b,sizeof(a)))return 1;
        bowl_features_add(&original,a.a,a.g,i*.01f);bowl_features_add(&rotated,b.a,b.g,i*.01f);
    }
    BowlThrow a,b;
    if(!bowl_classify(&original,&a)||!bowl_classify(&rotated,&b))return 2;
    return memcmp(&a,&b,sizeof(a))?3:0;
}

static void finish_multiplayer_playback(void){
    mock_time=app.animation_start+(uint64_t)(game_duration(&app)*1000000)+10000;
    game_update_turn();
}
int test_multiplayer(void){
    for(unsigned count=1;count<=5;count++)for(int kind=0;kind<3;kind++){
        memset(&app,0,sizeof(app));app.tuning=bowl_defaults();healthy=calibrated=true;
        AppView view=kind==0?BOWLING_VIEW:kind==1?BASKETBALL_VIEW:CUP_PONG_VIEW;
        game_choose_players(view);if(app.view!=PLAYER_SETUP_VIEW)return 1;
        game_start_players(count);if(game_players(&app)->count!=count)return 2;
        for(unsigned player=0;player<count;player++){
            if(game_players(&app)->current!=player)return 3;
            if(kind==0){
                // Two rolls belong to the same player/frame; a miss consumes a roll.
                app.shot=(BowlThrow){.power=.5f};app.tuning.start_x=.7f;app.tuning.aim_deg=10;
                app.has_shot=true;game_finish_throw();
                if(app.game.ball!=1||app.turn_pending)return 4;
                finish_multiplayer_playback();if(game_players(&app)->current!=player)return 5;
                app.has_shot=true;game_finish_throw();if(!app.turn_pending)return 6;
            }else{
                app.shot=(BowlThrow){.power=.5f};app.has_shot=true;game_finish_throw();
                if(!app.turn_pending)return 7;
            }
            unsigned before=game_players(&app)->current;game_update_turn();
            if(game_players(&app)->current!=before)return 8; // no early player change
            finish_multiplayer_playback();
        }
        if(game_players(&app)->current!=0)return 9;
        const MultiplayerGame *m=game_players(&app);
        for(unsigned i=0;i<count;i++){
            if(kind==0){if(m->bowling[i].frame!=1||m->bowling[i].ball)return 10;}
            else if(m->toss[i].attempts!=1)return 11;
        }
        app_command("MENU");game_choose_players(view);game_start_players(count);
        m=game_players(&app);if(kind==0?m->bowling[0].frame!=1:m->toss[0].attempts!=1)return 12;
        game_reset();m=game_players(&app);
        for(unsigned i=0;i<count;i++)if(kind==0?m->bowling[i].frame!=0:m->toss[i].attempts!=0)return 13;
        // Finish all but the final player and verify completed players are skipped.
        MultiplayerGame *mutable=&app.multiplayer[kind];
        for(unsigned i=0;i<count;i++){
            if(kind==0)mutable->bowling[i].over=true;else mutable->toss[i].over=true;
        }
        if(kind==0)app.game.over=true;else if(kind==1)app.basketball.over=true;else app.cup_pong.over=true;
        app.has_shot=false;app.turn_pending=true;game_update_turn();
        if(app.view!=RESULTS_VIEW||!mutable->finished)return 14;
        game_reset();if(app.view!=view||game_players(&app)->finished)return 15;
    }
    return 0;
}
int test_multiplayer_bowling_tenth(void){
    memset(&app,0,sizeof(app));app.tuning=bowl_defaults();healthy=calibrated=true;
    game_choose_players(BOWLING_VIEW);game_start_players(2);
    for(unsigned i=0;i<18;i++)bowl_game_record(&app.game,0);
    game_store_player();
    // Pocket strike + fill balls: all three belong to player 1.
    app.tuning.start_x=.4f;app.tuning.aim_deg=2;
    for(unsigned i=0;i<3;i++){
        app.shot=(BowlThrow){.power=.5f,.hook=-.9f};app.has_shot=true;game_finish_throw();
        if(i<2&&app.turn_pending)return 1;
        finish_multiplayer_playback();
        if(game_players(&app)->current!=(i==2?1u:0u))return 2;
    }
    if(!app.multiplayer[0].bowling[0].over||app.game.frame)return 3;
    return 0;
}

int test_multiplayer_complete_matches(void){
    for(int kind=0;kind<3;kind++){
        memset(&app,0,sizeof(app));app.tuning=bowl_defaults();healthy=calibrated=true;
        AppView view=kind==0?BOWLING_VIEW:kind==1?BASKETBALL_VIEW:CUP_PONG_VIEW;
        game_choose_players(view);game_start_players(5);
        unsigned turns=0;
        while(app.view!=RESULTS_VIEW&&turns<110){
            app.shot=(BowlThrow){.power=0};app.has_shot=true;
            if(kind==0){app.tuning.start_x=.7f;app.tuning.aim_deg=10;}
            game_finish_throw();finish_multiplayer_playback();turns++;
        }
        if(app.view!=RESULTS_VIEW)return 1;
        const MultiplayerGame *m=game_players(&app);
        for(unsigned i=0;i<5;i++){
            if(kind==0){if(!m->bowling[i].over||m->bowling[i].total)return 2;}
            else if(!m->toss[i].over||m->toss[i].attempts!=(kind==1?10u:20u))return 3;
        }
        if(turns!=(kind==1?50u:100u))return 4;
    }
    return 0;
}
