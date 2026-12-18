//simulate lane travel followed by ball/pin contacts; store positions for later animation.
#include "bowling.h"
#include <math.h>
#include <string.h>
static void (*service_hook)(void);
void bowl_set_service_hook(void (*service)(void)){service_hook=service;}
static void service_network(void){if(service_hook)service_hook();}
static float clamp(float v,float lo,float hi){return fmaxf(lo,fminf(hi,v));}
BowlTuning bowl_defaults(void) { return (BowlTuning){0,0,1,3,0.15f,10,0.7f}; }
//validate named tuning parameters and their allowed ranges before changing the simulation settings.
bool bowl_set(BowlTuning *t,const char *key,float v) {
    if(!isfinite(v)) return false;
    #define SET(name,lo,hi) if(!strcmp(key,#name)){if(v<lo||v>hi)return false;t->name=v;return true;}
    SET(start_x,-BOWL_START_LIMIT,BOWL_START_LIMIT) SET(aim_deg,-10,10) SET(speed_gain,0.5f,2)
    SET(hook_gain,0,3) SET(friction,0,1) SET(hook_start,0,15.0f) SET(randomness,0,1)
    #undef SET
    return false;
}
//convert a pin index into triangular rack coordinates shared by physics and drawing.
void bowl_pin(int index,float *x,float *y) {
    int row=0;while(index>=row+1){index-=row+1;row++;}
    *x=(index-0.5f*row)*0.55f;*y=BOWL_HEAD_PIN_Y+row*0.476314f;
}
//advance a seeded generator so repeated simulations with the same inputs are reproducible.
static float random_signed(unsigned *seed) {
    *seed=*seed*1664525u+1013904223u;
    return ((float)((*seed>>8)&0xffffff)/16777215.0f)*2-1;
}
//bounded planar approximation: standing pins are circles; falling pins become
//oriented capsules along their fall direction. Dimensions follow USBC ratios;
//tipping thresholds, drag and fall time remain gameplay approximations.
//no strike/split is awarded by a lookup rule: every down bit needs an impulse.
typedef struct { float x,y,vx,vy,r,inv_mass; float ux,uy,half_length,fall_time; } Body;
//closest points of two projected pin axes. Standing pins/ball have zero length.
//find closest points on the bodies; zero-length axes represent the ball and standing pins.
static void contact_points(const Body *a,const Body *b,float *dx,float *dy){
    float ax=a->ux*a->half_length,ay=a->uy*a->half_length;
    float bx=b->ux*b->half_length,by=b->uy*b->half_length;
    float rx=a->x-ax-(b->x-bx),ry=a->y-ay-(b->y-by);
    float aa=4*(ax*ax+ay*ay),bb=4*(bx*bx+by*by),ab=4*(ax*bx+ay*by);
    float ar=2*(ax*rx+ay*ry),br=2*(bx*rx+by*ry),s=0,t=0;
    if(aa>1e-9f){float denom=aa*bb-ab*ab;s=denom>1e-9f?clamp((ab*br-ar*bb)/denom,0,1):0;}
    if(bb>1e-9f){t=clamp((ab*s+br)/bb,0,1);if(aa>1e-9f)s=clamp((ab*t-ar)/aa,0,1);}
    else if(aa>1e-9f)s=clamp(-ar/aa,0,1);
    *dx=(b->x-bx+2*bx*t)-(a->x-ax+2*ax*s);
    *dy=(b->y-by+2*by*t)-(a->y-ay+2*ay*s);
}
//save a bounded pin-position snapshot for animation instead of storing every physics step.
static void rack_frame(BowlPath *p,const Body *b,float time,unsigned down) {
    if(p->pin_frames&&p->pins[p->pin_frames-1].t>=time)return;
    if(p->pin_frames>=BOWL_PIN_FRAMES)return;
    BowlPinFrame *f=&p->pins[p->pin_frames++];f->t=time;f->down=down;
    for(int i=0;i<BOWL_PIN_COUNT;i++){f->x[i]=b[i+1].x;f->y[i]=b[i+1].y;}
}
//separate overlapping bodies, apply a collision impulse, and mark pins down when the impulse tips them.
static void rack_collision(Body *a,Body *b,unsigned *down,int ai,int bi) {
    if(a->r==0||b->r==0)return;
    float dx,dy;contact_points(a,b,&dx,&dy);
    float r=a->r+b->r,d2=dx*dx+dy*dy;
    if(d2>r*r)return;
    float distance=sqrtf(d2),nx=distance>1e-6f?dx/distance:0;
    float ny=distance>1e-6f?dy/distance:1;
    float inverse=a->inv_mass+b->inv_mass;
    float overlap=fmaxf(0,r-distance-0.0001f)*0.8f/inverse;
    a->x-=nx*overlap*a->inv_mass;a->y-=ny*overlap*a->inv_mass;
    b->x+=nx*overlap*b->inv_mass;b->y+=ny*overlap*b->inv_mass;
    float relative=(b->vx-a->vx)*nx+(b->vy-a->vy)*ny;
    if(relative>=0)return; //separating contacts must not gain another impulse
    float impulse=-(1.0f+(ai==0?0.45f:0.67f))*relative/inverse;
    a->vx-=impulse*nx*a->inv_mass;a->vy-=impulse*ny*a->inv_mass;
    b->vx+=impulse*nx*b->inv_mass;b->vy+=impulse*ny*b->inv_mass;
    if(ai>0&&impulse*a->inv_mass>=0.35f)*down|=1u<<(ai-1);
    if(bi>0&&impulse*b->inv_mass>=0.35f)*down|=1u<<(bi-1);
}
//step ball and pin motion at 240 hz after contact, allowing falling pins to knock into neighbors.
static void simulate_rack(BowlPath *p,float x,float y,float vx,float vy,float time,float friction) {
    Body b[11]={{x,y,vx,vy,BOWL_BALL_RADIUS,1.0f/6.8f}};
    for(int i=0;i<BOWL_PIN_COUNT;i++){
        bowl_pin(i,&b[i+1].x,&b[i+1].y);
        b[i+1].r=(p->standing&(1u<<i))?BOWL_PIN_RADIUS:0;b[i+1].inv_mass=1.0f/1.59f;
    }
    unsigned down=0;bool ball_active=true;
    const float dt=1.0f/240.0f;
    rack_frame(p,b,time,down);
    for(unsigned step=0;step<720;step++){
        if((step&3u)==0)service_network();
        //resolve the first swept ball contact before advancing beyond it.
        for(int pass=0;pass<2;pass++){
            if(ball_active)for(int i=1;i<=BOWL_PIN_COUNT;i++)rack_collision(&b[0],&b[i],&down,0,i);
            for(int i=1;i<=BOWL_PIN_COUNT;i++)for(int j=i+1;j<=BOWL_PIN_COUNT;j++){
                if(b[i].vx||b[i].vy||b[j].vx||b[j].vy)rack_collision(&b[i],&b[j],&down,i,j);
            }
        }
        for(int i=0;i<=BOWL_PIN_COUNT;i++){
            if(i==0&&!ball_active)continue;
            float speed=sqrtf(b[i].vx*b[i].vx+b[i].vy*b[i].vy);
            float drag=speed>0?fmaxf(0,1-(i?0.8f:friction)*dt/speed):0;
            b[i].vx*=drag;b[i].vy*=drag;
            if(i>0&&speed<0.03f)b[i].vx=b[i].vy=0;
            float nx=b[i].x+b[i].vx*dt,ny=b[i].y+b[i].vy*dt;
            if(i==0){
                float edge=BOWL_HALF_WIDTH-BOWL_BALL_RADIUS,u=1;
                if(fabsf(nx)>edge){u=clamp(((nx>0?edge:-edge)-b[i].x)/(nx-b[i].x),0,1);p->gutter=true;ball_active=false;}
                if(ny>=BOWL_LENGTH){float end=(BOWL_LENGTH-b[i].y)/(ny-b[i].y);if(end<u){u=end;p->gutter=false;}ball_active=false;}
                if(ny<BOWL_HEAD_PIN_Y-0.7f){ball_active=false;p->stopped=true;}
                b[i].x+=(nx-b[i].x)*u;b[i].y+=(ny-b[i].y)*u;
                if(speed<0.1f){ball_active=false;p->stopped=true;}
            }else{
                if(b[i].r==0)continue;
                b[i].x=nx;b[i].y=ny;
                if(down&(1u<<(i-1))){
                    if(b[i].fall_time==0){
                        float length=hypotf(b[i].vx,b[i].vy);
                        b[i].ux=length>1e-6f?b[i].vx/length:0;b[i].uy=length>1e-6f?b[i].vy/length:1;
                    }
                    b[i].fall_time+=dt;
                    b[i].half_length=0.30f*clamp(b[i].fall_time/0.18f,0,1);
                    b[i].r=0.08f;
                }
                //pins leaving the deck are removed from further contacts.
                if(fabsf(nx)>2.2f||ny>BOWL_LENGTH+0.5f||ny<BOWL_HEAD_PIN_Y-0.9f){b[i].vx=b[i].vy=0;b[i].r=0;}
            }
        }
        time+=dt;
        if((step%2==1||!ball_active)&&p->count<BOWL_PATH_MAX){
            BowlPoint last=p->points[p->count-1];
            if(ball_active||b[0].x!=last.x||b[0].y!=last.y)
                p->points[p->count++]=(BowlPoint){b[0].x,b[0].y,time};
        }
        if(step%16==15)rack_frame(p,b,time,down); //15 Hz pin animation, bounded RAM
    }
    rack_frame(p,b,time,down);
    for(unsigned bits=down;bits;bits>>=1)p->knocked+=bits&1u;
    p->duration=time;
}
//step lane travel at 120 hz and find the earliest pin, gutter, or lane-end crossing in each segment.
void bowl_simulate_rack(const BowlThrow *s,const BowlTuning *t,unsigned seed,unsigned standing,BowlPath *p) {
    memset(p,0,sizeof(*p));p->pin=-1;p->standing=standing&BOWL_FULL_RACK;
    //at randomness=1: at most +/-0.5 degree aim and +/-2% initial speed.
    float angle=(t->aim_deg+0.5f*t->randomness*random_signed(&seed))*0.01745329252f;
    p->speed=(3.0f+3.0f*s->power)*t->speed_gain*(1+0.02f*t->randomness*random_signed(&seed));
    //longer approach: retain usable hooks without automatically curving into a gutter.
    p->hook_accel=0.65f*s->hook*t->hook_gain;
    float x=t->start_x,y=0,vx=sinf(angle)*p->speed,vy=cosf(angle)*p->speed,time=0;
    const float dt=1.0f/120;
    p->points[p->count++]=(BowlPoint){x,y,time};
    for(unsigned n=1;n<BOWL_PATH_MAX;n++) {
        if((n&3u)==1)service_network();
        float progress=clamp((y-t->hook_start)/4.0f,0,1);
        //smooth finite hook phase, then straight roll at the acquired entry angle.
        float ramp=16*progress*progress*(1-progress)*(1-progress);
        float speed=sqrtf(vx*vx+vy*vy);
        if(speed<0.1f || vy<=0){p->stopped=true;break;}
        float drag=fmaxf(0,1-t->friction*dt/speed);
        vx=vx*drag+p->hook_accel*ramp*dt;vy*=drag;
        //small steps plus a swept segment test prevent skipping pins at high speeds.
        float nx=x+vx*dt,ny=y+vy*dt,dx=nx-x,dy=ny-y;
        float earliest=1;int hit=-1;bool gutter=false,end=false;
        float edge=BOWL_HALF_WIDTH-BOWL_BALL_RADIUS;
        if(nx>edge || nx<-edge) { earliest=clamp(((nx>0?edge:-edge)-x)/dx,0,1);gutter=true; }
        if(ny>=BOWL_LENGTH) {
            float u=(BOWL_LENGTH-y)/dy;if(u<earliest){earliest=u;gutter=false;end=true;}
        }
        for(int i=0;i<10;i++) {
            if(!(p->standing&(1u<<i)))continue;
            float px,py;bowl_pin(i,&px,&py);
            float ox=x-px,oy=y-py,r=BOWL_BALL_RADIUS+BOWL_PIN_RADIUS;
            float A=dx*dx+dy*dy,B=2*(ox*dx+oy*dy),C=ox*ox+oy*oy-r*r;
            float discriminant=B*B-4*A*C;
            if(A>0 && discriminant>=0) {
                float u=(-B-sqrtf(discriminant))/(2*A);
                if(u>=0 && u<=earliest){earliest=u;hit=i;gutter=false;end=false;}
            }
        }
        time+=dt*earliest;x+=dx*earliest;y+=dy*earliest;
        p->points[p->count++]=(BowlPoint){x,y,time};
        if(hit>=0){
            p->pin=hit;
            simulate_rack(p,x,y,vx,vy,time,t->friction);
            return;
        }
        if(gutter || end){p->gutter=gutter;break;}
    }
    p->duration=p->points[p->count-1].t;
}

//run a throw against a full rack; scored spare attempts use the remaining-pin variant instead.
void bowl_simulate(const BowlThrow *s,const BowlTuning *t,unsigned seed,BowlPath *p) {
    bowl_simulate_rack(s,t,seed,BOWL_FULL_RACK,p);
}
