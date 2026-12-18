//reduce corrected imu samples to features, then estimate throw category, power, and hook.
#include "bowling.h"
#include <math.h>
#include <string.h>
#include <float.h>
#include "trained_model.h"
const char *bowl_labels[5]={"Straight slow","Straight normal","Straight fast","Hook left","Hook right"};
static float clamp(float v,float lo,float hi) { return fmaxf(lo,fminf(hi,v)); }
//reset accumulators and initialize extrema so the first sample sets valid minimum/maximum values.
void bowl_features_reset(BowlFeatures *f) {
    memset(f,0,sizeof(*f));
    for(int j=0;j<3;j++){ f->low[j]=FLT_MAX; f->high[j]=-FLT_MAX; }
}
//accumulate peak acceleration, gyro extremes, gyro integrals, and average-acceleration sums.
void bowl_features_add(BowlFeatures *f,const float a[3],const float g[3],float t) {
    f->peak=fmaxf(f->peak,sqrtf(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]));
    for(int j=0;j<3;j++) {
        f->low[j]=fminf(f->low[j],g[j]);f->high[j]=fmaxf(f->high[j],g[j]);
        if(f->count) f->integral[j]+=(g[j]+f->previous_g[j])*0.5f*(t-f->previous_t);
        f->sum_a[j]+=a[j];f->previous_g[j]=g[j];
    }
    f->previous_t=t;f->count++;
}
//reject short or inactive captures, normalize features, and compare them with trained class centers.
bool bowl_classify(const BowlFeatures *f,BowlThrow *r) {
    if(f->count<20) return false;
    float activity=0;
    for(int j=0;j<3;j++)activity=fmaxf(activity,fmaxf(fabsf(f->low[j]),fabsf(f->high[j])));
    if(f->peak<11.5f || activity<0.6f)return false;
    memset(r,0,sizeof(*r));r->peak=r->features[0]=f->peak;
    for(int j=0;j<3;j++) {
        r->features[1+j]=f->low[j];r->features[4+j]=f->high[j];
        r->features[7+j]=f->integral[j];r->features[10+j]=f->sum_a[j]/f->count;
    }
    float d[5],best=FLT_MAX;
    for(int c=0;c<5;c++) {
        d[c]=0;
        for(int j=0;j<13;j++) {
            float z=(r->features[j]-class_centers[c][j])/feature_scale[j];d[c]+=z*z/13.0f;
        }
        if(d[c]<best){best=d[c];r->label=c;}
    }
    float w[5],total=0;
    for(int c=0;c<5;c++){w[c]=expf(-(d[c]-best)/0.35f);total+=w[c];}
    //similarity weights, not calibrated probabilities. Straight classes contribute zero hook.
    r->certainty=w[r->label]/total;
    float hook=(w[4]-w[3])/total;
    r->hook=fabsf(hook)<0.12f ? 0 : copysignf((fabsf(hook)-0.12f)/0.88f,hook);
    r->power=clamp((f->peak-POWER_SLOW)/(POWER_FAST-POWER_SLOW),0,1);
#ifdef WIRELESS_TARGET_MODEL
    //three nearby accepted gestures estimate user-reviewed power and hook.
    float best_d[3]={FLT_MAX,FLT_MAX,FLT_MAX};int nearest[3]={0,0,0};
    for(int i=0;i<TRAINING_TRIALS;i++){
        float distance=0;
        for(int j=0;j<13;j++){float z=(r->features[j]-training_features[i][j])/feature_scale[j];distance+=z*z/13.0f;}
        for(int k=0;k<3;k++)if(distance<best_d[k]){
            for(int q=2;q>k;q--){best_d[q]=best_d[q-1];nearest[q]=nearest[q-1];}
            best_d[k]=distance;nearest[k]=i;break;
        }
    }
    float weight=0,power=0,learned_hook=0;
    for(int k=0;k<3;k++){float w=1/(.05f+best_d[k]);weight+=w;power+=w*training_targets[nearest[k]][0];learned_hook+=w*training_targets[nearest[k]][1];}
    r->power=clamp(power/weight,0,1);r->hook=clamp(learned_hook/weight,-1,1);
#endif
    return true;
}
