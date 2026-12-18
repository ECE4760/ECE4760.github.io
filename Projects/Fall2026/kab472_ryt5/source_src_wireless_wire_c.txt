//validate packet contents and compare wrapping sequence numbers before accepting remote state.
#include "wireless/wire.h"
#include <math.h>
bool wire_newer(uint32_t n,uint32_t p){return (int32_t)(n-p)>0;}
bool wire_valid(const WirePacket *p,unsigned n,unsigned kind){
    if(n!=sizeof(*p)||p->magic!=WIRE_MAGIC||p->version!=WIRE_VERSION||p->kind!=kind||!p->session)return false;
    if(kind==WIRE_COMMAND)return p->operation<=OP_THROW&&p->phase<=1;
    if(p->raw_total>WIRE_RAW_MAX||p->raw_count>WIRE_RAW_CHUNK||p->raw_start>p->raw_total||p->raw_start+p->raw_count>p->raw_total)return false;
    for(unsigned i=0;i<p->raw_count;i++){
        if(p->raw[i].elapsed_us>=3000000)return false;
        for(int j=0;j<3;j++)if(!isfinite(p->raw[i].a[j])||!isfinite(p->raw[i].g[j]))return false;
    }
    if(p->calibration_error[127]!=0)return false;
    if(p->state>7||p->phase>2||p->countdown>3||p->healthy>1||p->calibrated>1||p->joy_x>4095||p->joy_y>4095)return false;
    if(p->state==5){
        if(p->shot.label<0||p->shot.label>4||!isfinite(p->shot.power)||p->shot.power<0||p->shot.power>1||
           !isfinite(p->shot.hook)||fabsf(p->shot.hook)>1||!isfinite(p->shot.peak)||!isfinite(p->shot.certainty)||p->shot.certainty<0||p->shot.certainty>1)return false;
        for(unsigned i=0;i<13;i++)if(!isfinite(p->shot.features[i]))return false;
    }
    return true;
}
