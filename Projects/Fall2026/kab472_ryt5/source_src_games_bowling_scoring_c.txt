//track standing pins and ten-frame scoring, including delayed strike/spare bonuses.
#include "bowling.h"
#include <string.h>

static unsigned pin_count(unsigned mask) {
    unsigned n=0;for(;mask;mask>>=1)n+=mask&1u;return n;
}
//clear the scorecard and restore all pins; -1 marks rolls or cumulative scores not yet known.
void bowl_game_reset(BowlGame *g) {
    memset(g,0,sizeof(*g));
    for(int f=0;f<10;f++){
        g->cumulative[f]=-1;
        for(int b=0;b<3;b++)g->rolls[f][b]=-1;
    }
    g->standing=BOWL_FULL_RACK;g->initialized=true;
}
//flatten recorded rolls so strike and spare bonuses can use later throws across frame boundaries.
static void game_score(BowlGame *g) {
    int flat[21],n=0,cursor=0,total=0;
    for(int f=0;f<10;f++)for(int b=0;b<3;b++)
        if(g->rolls[f][b]>=0)flat[n++]=g->rolls[f][b];
    for(int f=0;f<10;f++)g->cumulative[f]=-1;
    for(int f=0;f<10&&cursor<n;f++){
        int value;
        if(f==9){
            if(!g->over)break;
            value=0;for(int b=0;b<3;b++)if(g->rolls[f][b]>=0)value+=g->rolls[f][b];
        }else if(flat[cursor]==10){
            if(cursor+2>=n)break;
            value=10+flat[cursor+1]+flat[cursor+2];cursor++;
        }else{
            if(cursor+1>=n)break;
            value=flat[cursor]+flat[cursor+1];
            if(value==10){if(cursor+2>=n)break;value+=flat[cursor+2];}
            cursor+=2;
        }
        total+=value;g->cumulative[f]=total;
    }
    g->total=(unsigned)total;
}
//accept only currently standing pins, advance the frame, and grant tenth-frame bonus rolls when earned.
bool bowl_game_record(BowlGame *g,unsigned knocked) {
    if(!g->initialized||g->over||(knocked&~g->standing))return false;
    unsigned f=g->frame,b=g->ball,count=pin_count(knocked);
    g->rolls[f][b]=(int)count;g->standing&=~knocked;
    if(f<9){
        if(b==1||count==10){g->frame++;g->ball=0;g->standing=BOWL_FULL_RACK;}
        else g->ball=1;
    }else if(b==0){
        g->ball=1;if(count==10)g->standing=BOWL_FULL_RACK;
    }else if(b==1){
        if(g->rolls[9][0]==10||g->rolls[9][0]+(int)count==10){
            g->ball=2;
            if(g->rolls[9][0]<10||count==10)g->standing=BOWL_FULL_RACK;
        }else g->over=true;
    }else g->over=true;
    game_score(g);return true;
}
