//collect reviewed training throws, assemble raw samples, and wait for the host save acknowledgment.
#include "collection.h"
#include "session.h"
#include "app/app.h"
#include "app/input_source.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
static WireSample raw[WIRE_RAW_MAX];
static bool seen[WIRE_RAW_MAX];
static unsigned raw_total,raw_received,owner,request,target;
static char token[64],last_saved[64];
unsigned collection_total(void){unsigned n=0;for(int i=0;i<5;i++)n+=app.collection_counts[i];return n;}
static void next_category(void){
    unsigned best=0;for(unsigned i=1;i<5;i++)if(app.collection_counts[i]<app.collection_counts[best])best=i;
    app.collection_requested=app.collection_label=best;
}
void collection_cancel(void){
    app.collection_review=app.collection_saving=false;app.collection_raw=0;
    raw_total=raw_received=owner=request=target=0;memset(seen,0,sizeof(seen));token[0]=0;
}
//assemble repeated raw-sample chunks into the current capture for review and host logging.
void collection_receive(const WirePacket *p){
    if(!app.collecting||p->state!=PLAYING||!p->raw_total)return;
    if(owner!=p->session||request!=p->request||target!=p->target){
        collection_cancel();owner=p->session;request=p->request;target=p->target;raw_total=p->raw_total;
        snprintf(token,sizeof(token),"%08x-%08x-%08x",target,owner,request);
    }
    if(p->raw_total!=raw_total)return;
    for(unsigned i=0;i<p->raw_count;i++){
        unsigned at=p->raw_start+i;
        if(!seen[at]){seen[at]=true;raw_received++;}raw[at]=p->raw[i];
    }
    app.collection_raw=raw_received;
}
void collection_result(void){
    if(!app.collecting)return;
    app.collection_prediction=app.shot;app.target_power=app.shot.power;app.target_hook=app.shot.hook;
    app.collection_label=app.collection_requested;app.collection_review=true;app.collection_row=0;
}
//recalculate the preview from the current shot and settings, then restart its animation.
static void preview(void){app.shot.power=app.target_power;app.shot.hook=app.target_hook;bowling_tuning_simulate();}
void collection_adjust(int direction){
    mutex_enter_blocking(&app_lock);
    if(app.collection_review&&!app.collection_saving){
        unsigned i=app.collection_row;
        if(i==0)app.collection_label=(app.collection_label+(direction>0?1:4))%5;
        if(i==1)app.target_power=fmaxf(0,fminf(1,app.target_power+.05f*direction));
        if(i==2)app.target_hook=fmaxf(-1,fminf(1,app.target_hook+.05f*direction));
        if(i>=3&&i<COLLECTION_SAVE){
            const char *keys[]={"start_x","aim_deg","speed_gain","hook_gain","friction","hook_start","randomness"};
            const float steps[]={.02f,.25f,.05f,.05f,.01f,.5f,.05f};
            const float lows[]={-BOWL_START_LIMIT,-10,.5f,0,0,0,0};
            const float highs[]={BOWL_START_LIMIT,10,2,3,1,15.0f,1};
            BowlTuning *t=&app.tuning;
            float v[]={t->start_x,t->aim_deg,t->speed_gain,t->hook_gain,t->friction,t->hook_start,t->randomness};
            unsigned j=i-3;
            bowl_set(t,keys[j],fmaxf(lows[j],fminf(highs[j],v[j]+direction*steps[j])));
        }
        if(i>=1&&i<COLLECTION_SAVE)preview();
    }
    mutex_exit(&app_lock);
}
//advance the review controls or begin saving the accepted sample.
void collection_select(void){
    if(app.collection_saving||collection_total()>=20)return;
    if(!app.collection_review){app_command(calibrated?"THROW":"CAL");return;}
    if(app.collection_row<COLLECTION_SAVE)return;
    if(app.collection_row==COLLECTION_SAVE){
        if(app.collection_counts[app.collection_label]>=4){puts("ERR,That label already has four samples; relabel or retry");return;}
        if(!raw_total||raw_received!=raw_total){puts("ERR,Waiting for complete wireless sample data");return;}
        mutex_enter_blocking(&app_lock);app.collection_saving=true;mutex_exit(&app_lock);
        puts("OK,Waiting for PC logger to save");return;
    }
    bool retry=app.collection_row==COLLECTION_RETRY;
    mutex_enter_blocking(&app_lock);collection_cancel();app.has_shot=false;app.state=calibrated?READY:NEED_CAL;
    //skip changes the requested category without counting an uncollected sample.
    if(!retry){for(unsigned i=1;i<=5;i++){unsigned c=(app.collection_requested+i)%5;if(app.collection_counts[c]<4){app.collection_requested=app.collection_label=c;break;}}}
    mutex_exit(&app_lock);source_request(OP_STOP);
    if(retry)app_command("THROW");
}
static void metadata(void){
    if(!app.collecting||!app.collection_saving||!app.collection_review||!token[0]||raw_received!=raw_total){puts("COLLECT_IDLE");return;}
    const BowlThrow *p=&app.collection_prediction;const BowlTuning *t=&app.tuning;
    printf("COLLECT_META,%s,%u,%u,%d,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%u,%u",token,app.collection_requested,app.collection_label,p->label,p->power,p->hook,p->certainty,p->peak,app.target_power,app.target_hook,shot_seed,raw_total);
    printf(",%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g",t->start_x,t->aim_deg,t->speed_gain,t->hook_gain,t->friction,t->hook_start,t->randomness);
    for(int i=0;i<13;i++)printf(",%.9g",p->features[i]);puts("");
}
//handle the host logger protocol, including confirmation that a reviewed sample was saved.
bool collection_command(const char *line){
    unsigned counts[5]={0},at;char id[64],extra;
    float v[7];
    if(sscanf(line,"COLLECT_CONFIG %f %f %f %f %f %f %f %c",&v[0],&v[1],&v[2],&v[3],&v[4],&v[5],&v[6],&extra)==7){
        if(app.collection_review||app.state==COUNTDOWN||app.state==RECORDING||app.state==CALIBRATING){puts("OK,Configuration retained during capture/review");return true;}
        const char *keys[]={"start_x","aim_deg","speed_gain","hook_gain","friction","hook_start","randomness"};
        BowlTuning t=app.tuning;
        for(int i=0;i<7;i++)if(!bowl_set(&t,keys[i],v[i])){puts("ERR,Invalid saved lane settings");return true;}
        mutex_enter_blocking(&app_lock);app.tuning=t;mutex_exit(&app_lock);puts("OK,Lane settings restored");return true;
    }
    if(!strcmp(line,"COLLECT")||sscanf(line,"COLLECT %u %u %u %u %u %c",&counts[0],&counts[1],&counts[2],&counts[3],&counts[4],&extra)==5){
        if(app.collecting&&(app.collection_review||app.state==COUNTDOWN||app.state==RECORDING||app.state==CALIBRATING||!strcmp(line,"COLLECT"))){puts("OK,Collection already active");return true;}
        for(int i=0;i<5;i++)if(counts[i]>4){puts("ERR,Invalid collection counts");return true;}
        if(app.state==COUNTDOWN||app.state==RECORDING||app.state==CALIBRATING){puts("ERR,Finish capture first");return true;}
        source_request(OP_STOP);mutex_enter_blocking(&app_lock);
        app.view=BOWLING_TUNING_VIEW;app.collecting=true;collection_cancel();app.has_shot=false;
        memcpy(app.collection_counts,counts,sizeof(counts));next_category();app.state=calibrated?READY:NEED_CAL;
        mutex_exit(&app_lock);puts("OK,Collection started; run tools/collect_bowling_wireless.py");return true;
    }
    if(!strcmp(line,"COLLECT_STATUS")){metadata();return true;}
    if(sscanf(line,"COLLECT_RAW %63s %u %c",id,&at,&extra)==2){
        if(!app.collection_saving||strcmp(id,token)||at>=raw_total||!seen[at]){puts("ERR,Sample unavailable");return true;}
        WireSample *r=&raw[at];printf("COLLECT_RAW,%s,%u,%u",token,at,r->elapsed_us);
        for(int j=0;j<3;j++)printf(",%.9g",r->a[j]);for(int j=0;j<3;j++)printf(",%.9g",r->g[j]);puts("");return true;
    }
    if(sscanf(line,"COLLECT_SAVED %63s %c",id,&extra)==1){
        if(!strcmp(id,last_saved)){puts("OK,saved");return true;}
        if(!app.collection_saving||strcmp(id,token)){puts("ERR,Save token mismatch");return true;}
        mutex_enter_blocking(&app_lock);strcpy(last_saved,token);app.collection_counts[app.collection_label]++;
        collection_cancel();app.has_shot=false;next_category();app.state=calibrated?READY:NEED_CAL;mutex_exit(&app_lock);
        source_request(OP_STOP);puts("OK,saved");return true;
    }
    return false;
}
