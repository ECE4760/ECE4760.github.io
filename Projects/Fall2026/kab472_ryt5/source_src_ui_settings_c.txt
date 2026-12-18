//draw the top-down bowling tuning tools and adjust parameters for replay and sample review.
#include "settings.h"
#include "app/app.h"
#include "ui/draw.h"
#include "games/bowling/session.h"
#include "games/bowling/view.h"
#include "games/bowling/collection.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static const char *keys[]={"start_x","aim_deg","speed_gain","hook_gain","friction","hook_start","randomness"};
static const float steps[]={0.02f,0.25f,0.05f,0.05f,0.01f,0.5f,0.05f};
static const float lows[]={-BOWL_START_LIMIT,-10,0.5f,0,0,0,0};
static const float highs[]={BOWL_START_LIMIT,10,2,3,1,15.0f,1};
static void values(const BowlTuning *t,float *v){
    v[0]=t->start_x;v[1]=t->aim_deg;v[2]=t->speed_gain;v[3]=t->hook_gain;
    v[4]=t->friction;v[5]=t->hook_start;v[6]=t->randomness;
}
void tuning_adjust(int direction){
    mutex_enter_blocking(&app_lock);
    float v[7];values(&app.tuning,v);unsigned i=app.tuning_index;
    float next=fmaxf(lows[i],fminf(highs[i],v[i]+direction*steps[i]));
    if(next!=v[i]&&bowl_set(&app.tuning,keys[i],next)&&app.has_shot)bowling_tuning_simulate();
    mutex_exit(&app_lock);
}
void draw_settings_selection(const AppState *d){
    ui_button_highlight(24,100,592,80,d->settings_index==0);
    ui_button_highlight(24,200,592,64,d->settings_index==1);
}
void draw_settings(const AppState *d){
    clearLowFrame(0,WHITE);ui_title(24,22,BLUE,"SETTINGS");
    ui_label(26,65,BLACK,"TUNING VIEW / select a game");
    ui_button(24,100,592,80,"BOWLING","Top-down lane / live physics controls",d->settings_index==0);
    ui_button(24,200,592,64,"BACK","Return to previous screen",d->settings_index==1);
    ui_label(26,300,BLACK,"Joystick up/down: choose / RED: select");
    ui_label(26,326,BLACK,"USB: TUNE opens bowling tuning. BACK returns.");
    ui_label(26,352,BLACK,"SET name value and RESET also work via USB.");
    ui_label(26,378,BLUE,"Tuning carries over to normal bowling.");
}
//expand lateral display scale 4x to make small aim/hook differences legible.
//every point still uses the actual shared physics coordinates.
#define MAP_SCALE 16.0f
#define MAP_BOTTOM 418
#define MAP_CENTER 124
static int tx(float x){return MAP_CENTER+(int)lroundf(x*MAP_SCALE*4*DISPLAY_X_CORRECTION);}
static int ty(float y){return MAP_BOTTOM-(int)lroundf(y*MAP_SCALE);}
static void draw_tuning_status(const AppState *d){
    char line[100];
    const char *status=d->is_calibrated?"Hold RED: record / release: finish":"Flat +Z up / RED: calibrate";
    if(d->state==CALIBRATING)status="CALIBRATING / keep still";
    if(d->state==COUNTDOWN){snprintf(line,sizeof(line),"GET READY: %u",d->countdown);status=line;}
    if(d->state==RECORDING)status=d->phase==1?"RECORDING / release RED to finish":"HOLD STILL";
    if(d->state==BAD_CAPTURE)status="Capture rejected / RED: retry";
    if(d->collecting&&d->collection_review)status=d->collection_saving?"SAVING TO PC / please wait":"Review label and trajectory, then SAVE";
    if(d->collecting){unsigned n=0;for(int i=0;i<5;i++)n+=d->collection_counts[i];if(n==20)status="COLLECTION COMPLETE";}
    if(d->state==SENSOR_ERROR||!d->sensor_ok)status="IMU ERROR / check wiring and reboot controller";
    if(!d->wireless_connected)status="CONTROLLER OFFLINE / power on handheld Pico W";
    bool error=!d->wireless_connected||!d->sensor_ok||d->state==SENSOR_ERROR||d->state==BAD_CAPTURE;
    ui_label(20,66,error?RED:d->state==RECORDING&&d->phase==1?MED_GREEN:BLUE,status);
}
static void draw_tuning_diagnostics(const AppState *d){
    char line[100];
    snprintf(line,sizeof(line),"Samples %u / I2C %u / gaps %u / rail %u",d->samples,d->errors,d->missed,d->rail);ui_label(215,432,DARK_BLUE,line);
}
static void draw_tuning_raw_count(const AppState *d){
    char line[80];snprintf(line,sizeof(line),"Raw samples received: %u",d->collection_raw);
    ui_label(215,344,BLACK,line);
}
void draw_bowling_tuning_capture(const AppState *d,bool status,bool diagnostics){
    if(status){fillRect(20,66,596,8,WHITE);draw_tuning_status(d);}
    if(diagnostics){fillRect(215,432,406,8,WHITE);draw_tuning_diagnostics(d);}
}
void draw_bowling_tuning_raw(const AppState *d){
    if(d->collecting&&d->collection_review){fillRect(215,344,406,8,WHITE);draw_tuning_raw_count(d);}
}
static void draw_tuning_panel(const AppState *d){
    char line[100];
    ui_label(215,96,BLUE,"PARAMETER        VALUE     STEP");
    float v[7];values(&d->tuning,v);
    for(int i=0;i<7;i++){
        int y=118+i*25;
        bool selected=d->tuning_index==(unsigned)i;
        if(selected){fillRect(207,y-4,406,20,LIGHT_BLUE);drawRect(207,y-4,406,20,BLUE);}
        snprintf(line,sizeof(line),"%c %-12s  %+.2f    %.2f",d->tuning_index==(unsigned)i?'>':' ',keys[i],v[i],steps[i]);
        drawTextGLCD(215,y,line,BLACK,selected?LIGHT_BLUE:WHITE);
    }
    if(d->tuning_index==7)fillRect(207,279,406,17,LIGHT_BLUE);
    drawTextGLCD(215,284,"COLLECT SAMPLES (20) / RED to start",BLUE,d->tuning_index==7?LIGHT_BLUE:WHITE);
    ui_label(215,301,BLUE,"UP/DOWN: select / LEFT/RIGHT: edit");
    ui_label(215,318,BLUE,"RED: capture / UP + RED: Settings");
    if(d->tuning_index<7){snprintf(line,sizeof(line),"Range: %+.2f to %+.2f",lows[d->tuning_index],highs[d->tuning_index]);ui_label(215,335,BLACK,line);}
    if(d->has_shot){
        snprintf(line,sizeof(line),"%s / power %.2f / hook %+.2f",bowl_labels[d->shot.label],d->shot.power,d->shot.hook);ui_label(215,356,BLUE,line);
        snprintf(line,sizeof(line),"Speed %.2f / hook accel %+.2f",d->path.speed,d->path.hook_accel);ui_label(215,373,BLACK,line);
        float travel=d->path.pin_frames?d->path.pins[0].t:d->path.duration;
        float entry=0;
        for(unsigned i=1;i<d->path.count;i++)if(d->path.points[i].t>=travel-0.0001f){
            const BowlPoint *a=&d->path.points[i-1],*b=&d->path.points[i];
            entry=atan2f(b->x-a->x,b->y-a->y)*57.29578f;break;
        }
        snprintf(line,sizeof(line),"Entry %+.1f deg / pin %d / down %u",entry,d->path.pin+1,d->path.knocked);ui_label(215,390,BLACK,line);
        if(d->path.knocked&&d->path.knocked<10){
            snprintf(line,sizeof(line),"%u PINS DOWN / full trajectory shown",d->path.knocked);
            ui_label(215,407,BLUE,line);
        }else ui_label(215,407,BLUE,bowling_path_result(&d->path));
    }else ui_label(215,373,BLUE,"Capture a throw to compare settings.");
    if(d->collecting){
        fillRect(207,88,425,340,WHITE);
        unsigned total=0;for(int i=0;i<5;i++)total+=d->collection_counts[i];
        snprintf(line,sizeof(line),"COLLECTION: %u / 20 saved",total);ui_label(215,96,BLUE,line);
        snprintf(line,sizeof(line),"Requested: %s",bowl_labels[d->collection_requested]);ui_label(215,117,BLACK,line);
        snprintf(line,sizeof(line),"Counts: %u %u %u %u %u / target 4 each",d->collection_counts[0],d->collection_counts[1],d->collection_counts[2],d->collection_counts[3],d->collection_counts[4]);ui_label(215,137,BLACK,line);
        if(total>=20){ui_label(215,180,BLUE,"SESSION COMPLETE / 20 CSVs saved");ui_label(215,205,BLACK,"Hold RED to return to Settings.");}
        else if(d->collection_review){
            const char *names[]={"Label","Desired power","Desired hook","Start position","Aim angle (deg)","Speed gain","Hook gain","Friction","Hook start (distance)","Randomness","SAVE","RETRY","SKIP"};
            float params[7];values(&d->tuning,params);
            //keep SAVE, RETRY, and SKIP together on the last page.
            unsigned first=(d->collection_row/5)*5;
            snprintf(line,sizeof(line),"Page %u/3 / %s",first/5+1,first==10?"CHOOSE AN ACTION":"THROW SETTINGS");
            ui_label(215,157,BLUE,line);
            for(unsigned i=first;i<COLLECTION_ROWS&&i<first+5;i++){
                int y=180+(i-first)*25;
                bool selected=d->collection_row==i;
                if(selected){fillRect(207,y-4,406,20,LIGHT_BLUE);drawRect(207,y-4,406,20,BLUE);}
                if(i==0)snprintf(line,sizeof(line),"Label: %s",bowl_labels[d->collection_label]);
                else if(i<3)snprintf(line,sizeof(line),"%s: %+.2f",names[i],i==1?d->target_power:d->target_hook);
                else if(i<COLLECTION_SAVE)snprintf(line,sizeof(line),"%s: %+.2f",names[i],params[i-3]);
                else snprintf(line,sizeof(line),"%s / press RED",names[i]);
                drawTextGLCD(215,y,line,BLACK,selected?LIGHT_BLUE:WHITE);
            }
            snprintf(line,sizeof(line),"Prediction: %s",bowl_labels[d->collection_prediction.label]);ui_label(215,323,BLUE,line);
            draw_tuning_raw_count(d);
            ui_label(215,367,BLUE,d->collection_saving?"SAVING / waiting for PC confirmation":"UP/DOWN choose / LEFT/RIGHT edit");
            if(d->collection_counts[d->collection_label]>=4)ui_label(215,389,RED,"Label full: relabel or retry");
            else ui_label(215,389,BLACK,"UP/DOWN continues to the next page");
            ui_label(215,407,BLUE,"Page 3: SAVE / RETRY / SKIP");
        }else{
            ui_label(215,175,BLUE,"Perform the requested throw.");
            ui_label(215,200,BLACK,"Click RED: calibrate / hold RED: record.");
            ui_label(215,225,BLACK,"Then confirm label and desired trajectory.");
            ui_label(215,270,BLUE,"Keep the PC logger running over USB.");
        }
    }
    drawHLine(207,426,406,LIGHT_BLUE);
    draw_tuning_diagnostics(d);
}
void draw_bowling_tuning(const AppState *d){
    clearLowFrame(0,WHITE);ui_title(20,12,BLUE,"BOWLING TUNING");
    ui_label(20,42,BLACK,"TOP DOWN / FULL RACK / NO SCORING");
    char line[100];
    draw_tuning_status(d);
    int left=tx(-BOWL_HALF_WIDTH),right=tx(BOWL_HALF_WIDTH),top=ty(BOWL_LENGTH);
    fillRect(left-6,top,right-left+13,MAP_BOTTOM-top+1,DARK_BLUE);
    fillRect(left,top,right-left+1,MAP_BOTTOM-top+1,ORANGE);
    drawHLine(left,MAP_BOTTOM,right-left+1,BLUE);
    for(int m=0;m<=18;m+=3){snprintf(line,sizeof(line),"%2d",m);ui_label(52,ty(m)-3,BLUE,line);drawHLine(left,ty(m),right-left+1,DARK_ORANGE);}
    ui_label(22,100,BLUE,"Lane: 18 x 1.96");
    ui_label(22,114,BLACK,"Width shown 4x");
    ui_label(85,430,BLUE,"RELEASE");
    if(d->has_shot){
        for(unsigned i=1;i<d->path.count;i++){
            const BowlPoint *a=&d->path.points[i-1],*b=&d->path.points[i];
            drawLine(tx(a->x),ty(a->y),tx(b->x),ty(b->y),BLUE);
        }
        if(d->path.count){const BowlPoint *end=&d->path.points[d->path.count-1];ui_fill_circle(tx(end->x),ty(end->y),3,RED);}
    }
    for(int i=0;i<10;i++){
        float x,y;bowl_pin(i,&x,&y);
        ui_fill_circle(tx(x),ty(y),2,d->has_shot&&d->path.pin==i?RED:WHITE);
    }
    drawHLine(left,ty(d->tuning.hook_start),right-left+1,MED_GREEN);
    ui_label(22,ty(d->tuning.hook_start)-4,MED_GREEN,"HOOK");
    ui_fill_circle(tx(d->tuning.start_x),MAP_BOTTOM,3,BLUE);
    draw_tuning_panel(d);
}
void draw_bowling_tuning_panel(const AppState *d){
    fillRect(207,88,425,356,WHITE);
    draw_tuning_panel(d);
    draw_bowling_tuning_capture(d,true,false);
}

bool settings_handle_command(const char *line){
    if(strncmp(line,"SET ",4)&&strcmp(line,"RESET")&&strcmp(line,"REPLAY"))return false;
    char key[32],extra;float value;
    bool set=sscanf(line,"SET %31s %f %c",key,&value,&extra)==2;
    if(set)for(char *p=key;*p;p++)if(*p>='A'&&*p<='Z')*p+='a'-'A';
    mutex_enter_blocking(&app_lock);
    bool ok=false;
    if(set)ok=bowl_set(&app.tuning,key,value);
    else if(!strcmp(line,"RESET")){app.tuning=bowl_defaults();ok=true;}
    else if(!strcmp(line,"REPLAY"))ok=app.has_shot;
    if(ok&&app.has_shot){
        if(app.view==BOWLING_TUNING_VIEW)bowling_tuning_simulate();
        else if(!strcmp(line,"REPLAY"))bowling_replay();
    }
    mutex_exit(&app_lock);
    puts(ok?"OK,tuning saved for next roll/replay started":"ERR,unknown command, out-of-range value, or no recorded throw");
    return true;
}
