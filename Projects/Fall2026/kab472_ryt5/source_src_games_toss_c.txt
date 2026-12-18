//simulate basketball and cup-pong flight, detect contacts, and store a timed path for playback.
#include "toss.h"
#include <math.h>
#include <string.h>

static float clamp(float x,float lo,float hi){return fmaxf(lo,fminf(hi,x));}
//clear attempts and score and restore the complete cup rack for a new player game.
void toss_game_reset(TossGame *g){
    memset(g,0,sizeof(*g));g->initialized=true;g->cups=BOWL_FULL_RACK;
}
//place cup centers in a four-row triangular rack used by both simulation and drawing.
void toss_cup_position(unsigned index,float *x,float *y){
    unsigned row=0,count=4;
    while(index>=count&&row<3){index-=count;row++;count--;}
    *x=((float)index-(count-1)*.5f)*CUP_PONG_CUP_SPACING;
    *y=CUP_PONG_RACK_BACK_Y-row*CUP_PONG_ROW_SPACING;
}
//map the normalized depth control to the front and back of the cup rack.
float toss_cup_target_y(float aim_y){
    return CUP_PONG_RACK_FRONT_Y+(CUP_PONG_RACK_BACK_Y-CUP_PONG_RACK_FRONT_Y)*clamp(aim_y,0,1);
}
//derive launch velocity from aim and motion strength, then integrate gravity and collision responses.
void toss_simulate(bool basketball,const BowlThrow *shot,float aim_x,float aim_y,
                   unsigned cups,TossPath *p){
    memset(p,0,sizeof(*p));p->cup=-1;p->cups_before=cups&BOWL_FULL_RACK;
    p->rim_at=p->score_at=p->out_at=-1;
    const float dt=1.0f/60,gravity=9.81f,r=basketball?.12f:.035f;
    float power=clamp(shot->power,0,1),hook=clamp(shot->hook,-1,1);
    float x=0,y=0,z=basketball?1.8f:.55f;
    float vy=basketball?5.6f:2.2f;
    float target_y=basketball?6:toss_cup_target_y(aim_y);
    float flight=target_y/vy;
    float target_x=clamp(aim_x,-1,1)*(basketball?1.8f:.65f)+hook*(basketball?.45f:.10f);
    float vx=target_x/flight;
    //medium strength reaches the aiming marker; motion changes range/height.
    float vz=basketball?4.7f+3.5f*power:
        (CUP_PONG_CUP_HEIGHT-z+.5f*gravity*flight*flight)/flight+(power-.5f)*2.4f;
    unsigned bounces=0;float settled_at=-1;
    p->points[p->count++]=(TossPoint){x,y,z,0};
    for(unsigned step=1;step<TOSS_POINTS;step++){
        float old_x=x,old_y=y,old_z=z;
        x+=vx*dt;y+=vy*dt;z+=vz*dt-.5f*gravity*dt*dt;vz-=gravity*dt;
        float t=step*dt;
        if(basketball&&!p->made){
            //a swept backboard plane prevents fast shots tunneling through it.
            float board=BASKETBALL_BACKBOARD_Y-r;
            if(old_y<board&&y>=board){
                float u=(board-old_y)/(y-old_y);
                float bx=old_x+(x-old_x)*u,bz=old_z+(z-old_z)*u;
                if(fabsf(bx)<.9f+r&&bz>2.9f-r&&bz<BASKETBALL_BACKBOARD_TOP+r){
                    y=board;vy=-fabsf(vy)*.55f;p->backboard=true;
                }
            }
            //torus contact around a horizontal hoop at (0, 6, 3.05).
            float radial=hypotf(x,y-6),dz=z-3.05f;
            float edge=radial-.4f,dist=hypotf(edge,dz);
            if(dist<r+.04f&&radial>.001f){
                float nx=(x/radial)*edge/fmaxf(dist,.001f);
                float ny=((y-6)/radial)*edge/fmaxf(dist,.001f);
                float nz=dz/fmaxf(dist,.001f),dot=vx*nx+vy*ny+vz*nz;
                if(dot<0){vx-=1.55f*dot*nx;vy-=1.55f*dot*ny;vz-=1.55f*dot*nz;}
                float push=r+.04f-dist;x+=nx*push;y+=ny*push;z+=nz*push;
                if(!p->rim)p->rim_at=t;
                p->rim=true;
            }
            if(old_z>3.05f&&z<=3.05f&&vz<0){
                float u=(old_z-3.05f)/(old_z-z);
                float hx=old_x+(x-old_x)*u,hy=old_y+(y-old_y)*u;
                if(hypotf(hx,hy-6)<.4f-r){p->made=true;p->score_at=t;vx*=.2f;vy*=.2f;}
            }
        }else if(!basketball&&!p->made&&old_z>CUP_PONG_CUP_HEIGHT&&z<=CUP_PONG_CUP_HEIGHT&&vz<0){
            float u=(old_z-CUP_PONG_CUP_HEIGHT)/(old_z-z);
            float cx=old_x+(x-old_x)*u,cy=old_y+(y-old_y)*u;
            for(unsigned i=0;i<10;i++){
                if(!(cups&(1u<<i)))continue;
                float px,py;toss_cup_position(i,&px,&py);
                float distance=hypotf(cx-px,cy-py);
                if(distance<.10f-r){
                    p->made=true;p->score_at=t;p->cup=(int)i;x=px;y=py;z=CUP_PONG_CUP_HEIGHT-.05f;
                    vx=vy=0;vz=-.2f;settled_at=t+.35f;break;
                }
                if(distance<.10f+r){
                    if(!p->rim)p->rim_at=t;
                    p->rim=true;z=CUP_PONG_CUP_HEIGHT+r;vz=fabsf(vz)*.35f;
                    vx+=(cx-px)*5;vy+=(cy-py)*5;break;
                }
            }
        }
        if(!basketball&&!p->made&&z>r&&z<CUP_PONG_CUP_HEIGHT){
            for(unsigned i=0;i<10;i++){
                if(!(cups&(1u<<i)))continue;
                float cx,cy;toss_cup_position(i,&cx,&cy);
                float dx=x-cx,dy=y-cy,distance=hypotf(dx,dy);
                float radius=.06f+.04f*z/CUP_PONG_CUP_HEIGHT+r;
                if(distance<radius&&distance>.001f){
                    float nx=dx/distance,ny=dy/distance,dot=vx*nx+vy*ny;
                    if(dot<0){vx-=1.5f*dot*nx;vy-=1.5f*dot*ny;}
                    x=cx+nx*radius;y=cy+ny*radius;p->side=true;
                }
            }
        }
        //court floor / tabletop. Off-table balls fall below the table instead.
        bool surface=basketball||(fabsf(x)<=CUP_PONG_TABLE_HALF_WIDTH&&y>=0&&y<=3);
        if(!p->made&&surface&&z<r&&vz<0){
            z=r;vz=-vz*(basketball?.55f:.6f);vx*=.8f;vy*=.8f;
            p->bounced=true;
            if(++bounces>=3)settled_at=t;
        }
        if(p->made&&!basketball&&z<.05f)z=.05f;
        if(p->made&&basketball&&z<r){z=r;if(settled_at<0)settled_at=t+.3f;}
        //cup pong keeps its first off-table crossing. Basketball needs the
        //complete path to distinguish an overshoot from a returning rebound.
        if(!basketball&&p->out_at<0&&(fabsf(x)>CUP_PONG_TABLE_HALF_WIDTH||y<0||y>3))p->out_at=t;
        p->points[p->count++]=(TossPoint){x,y,z,t};
        if((settled_at>=0&&t>=settled_at)||z<-1.2f||y>9||y<-1||fabsf(x)>4)break;
    }
    p->duration=p->points[p->count-1].t;
    if(basketball&&!p->made){
        for(unsigned i=0;i<p->count;i++){
            const TossPoint *q=&p->points[i];
            //going behind the hoop at rim height, or wide of the court,
            //isn't a yeet. The whole ball must clear the backboard's top.
            if(q->y<=BASKETBALL_BACKBOARD_Y)p->out_at=-1;
            else if(p->out_at<0&&q->z-r>BASKETBALL_BACKBOARD_TOP)p->out_at=q->t;
        }
    }
}
//award two points per basket or remove one made cup; finish when the attempt/rack limit is reached.
void toss_game_record(TossGame *g,bool basketball,const TossPath *p){
    if(g->over)return;
    g->attempts++;
    if(basketball){if(p->made)g->score+=2;g->over=g->attempts>=BASKETBALL_SHOTS;}
    else{
        if(p->made&&p->cup>=0&&p->cup<10&&(g->cups&(1u<<p->cup))){
            g->cups&=~(1u<<p->cup);g->score++;
        }
        g->over=!g->cups||g->attempts>=CUP_PONG_SHOTS;
    }
}
//interpolate adjacent trajectory points so animation time is independent of the physics sample rate.
TossPoint toss_sample(const TossPath *p,float seconds){
    if(!p->count)return (TossPoint){0};
    unsigned i=0;while(i+1<p->count&&p->points[i+1].t<=seconds)i++;
    TossPoint a=p->points[i];
    if(i+1<p->count){
        const TossPoint *b=&p->points[i+1];float u=clamp((seconds-a.t)/(b->t-a.t),0,1);
        a.x+=(b->x-a.x)*u;a.y+=(b->y-a.y)*u;a.z+=(b->z-a.z)*u;
    }
    return a;
}
