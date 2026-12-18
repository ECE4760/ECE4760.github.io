//render multiplayer scores and highlight the current player while respecting animation timing.
#include "players.h"
#include "draw.h"
#include "pico/stdlib.h"
#include <stdio.h>

char ui_player_color(unsigned player){
    static const char colors[MAX_PLAYERS]={RED,DARK_GREEN,MAGENTA,DARK_ORANGE,PINK};
    return colors[player%MAX_PLAYERS];
}
static unsigned shown_score(const AppState *d,const MultiplayerGame *m,unsigned player){
    bool bowling=d->view==BOWLING_VIEW;
    unsigned score=bowling?m->bowling[player].total:m->toss[player].score;
    float duration=bowling?d->path.duration:d->toss.duration;
    uint64_t now=time_us_64();
    bool pending=d->has_shot&&(now<d->animation_start||(now-d->animation_start)*1e-6f<duration);
    if(player==m->current&&pending){
        if(bowling)score=d->before_roll.total;
        else if(d->toss.made){unsigned points=d->view==BASKETBALL_VIEW?2:1;if(score>=points)score-=points;}
    }
    return score;
}
bool ui_player_header(const AppState *d,const MultiplayerGame *m,const char *game_name){
    if(!m->initialized||!m->count||m->count>MAX_PLAYERS)return false;
    char text[40];char current_color=ui_player_color(m->current);
    //toss games have room above their divider for a separate title and turn row.
    bool bowling=d->view==BOWLING_VIEW;
    int caption_y=bowling?2:6,turn_y=bowling?10:20,card_y=bowling?2:8;
    snprintf(text,sizeof(text),"%s / %u PLAYER%s",game_name,m->count,m->count==1?"":"S");
    ui_label(24,caption_y,BLACK,text);
    snprintf(text,sizeof(text),"P%u / %s",m->current+1,!d->wireless_connected?"OFFLINE":d->turn_pending?"FINISHING":"YOUR TURN");
    ui_title(24,turn_y,current_color,text);
    for(unsigned i=0;i<m->count;i++){
        int x=616-(int)(m->count-i)*58;char color=ui_player_color(i);
        drawRect(x,card_y,56,36,color);
        if(i==m->current)drawRect(x+1,card_y+1,54,34,color);
        snprintf(text,sizeof(text),"P%u",i+1);ui_label(x+22,card_y+2,color,text);
        unsigned score=shown_score(d,m,i);
        snprintf(text,sizeof(text),"%u",score);
        int digits=score>=100?3:score>=10?2:1;
        ui_title(x+(56-digits*16)/2,card_y+10,color,text);
    }
    return true;
}
