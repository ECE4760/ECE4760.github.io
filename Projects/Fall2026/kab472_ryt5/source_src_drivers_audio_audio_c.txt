//stream decoded audio samples to dac channel a using a hardware timer and spi.
/* MCP4822 channel A, matching Hunter Adams' Lab 1 SPI wiring.
 * Timer-driven streaming from flash; no audio DMA/PIO or render-core work.
 */
#include "audio.h"
#include "audio_assets.h"
#include "codec.h"
#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "hardware/timer.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static const uint8_t *data;
static unsigned samples,position,clip_id,alarm_num;
static volatile unsigned volume=65;
static AudioDecoder decoder;
static volatile bool muted;
static bool enabled;
static uint32_t next_tick;
static int last_dac=2048;
static const struct { const uint8_t *data;unsigned samples; } clips[]={
    [AUDIO_SILENT]={NULL,0},
    [AUDIO_THEME]={audio_theme,AUDIO_THEME_SAMPLES},
    [AUDIO_PINS]={audio_pins,AUDIO_PINS_SAMPLES},
    [AUDIO_STRIKE]={audio_strike,AUDIO_STRIKE_SAMPLES},
    [AUDIO_BASKETBALL_RIM]={audio_basketball_rim,AUDIO_BASKETBALL_RIM_SAMPLES},
    [AUDIO_BASKETBALL_SWISH]={audio_basketball_swish,AUDIO_BASKETBALL_SWISH_SAMPLES},
    [AUDIO_CUP_PONG_SUCCESS]={audio_cup_pong_success,AUDIO_CUP_PONG_SUCCESS_SAMPLES},
    [AUDIO_YEET]={audio_yeet,AUDIO_YEET_SAMPLES},
};
void audio_play(unsigned clip){
    if(!enabled)return;
    if(clip>=sizeof(clips)/sizeof(clips[0]))clip=AUDIO_SILENT;
    uint32_t irq=save_and_disable_interrupts();
    clip_id=clip;position=0;decoder=(AudioDecoder){0};
    data=clips[clip].data;samples=clips[clip].samples;
    restore_interrupts(irq);
}
static void audio_tick(void){
    timer_hw->intr=1u<<alarm_num;
    //keep the 12.5 kHz cadence; skip missed deadlines instead of a catch-up ISR storm.
    next_tick+=80;uint32_t now=timer_hw->timerawl;
    if((int32_t)(next_tick-now)<=0)next_tick=now+80;
    timer_hw->alarm[alarm_num]=next_tick;
    int target=2048;
    if(data&&position<samples){
        unsigned byte=data[position/2],code=position&1?byte>>4:byte&15;
        int pcm=audio_decode(&decoder,code);
        unsigned envelope=position<125?position:125;
        if(samples-position<envelope)envelope=samples-position;
        if(!muted)target+=(pcm*(int)volume/100/16)*(int)envelope/125;
        position++;
        if(position==samples){
            if(clip_id==AUDIO_THEME){position=0;decoder=(AudioDecoder){0};}
            else data=NULL;
        }
    }
    //only slew to midpoint when silent/muted; normal PCM is unfiltered.
    if(!data||muted){int delta=target-last_dac;if(delta>32)delta=32;if(delta< -32)delta=-32;target=last_dac+delta;}
    if(target<0)target=0;if(target>4095)target=4095;last_dac=target;
    uint16_t word=0x3000u|(unsigned)target; //a, unity gain, active
    gpio_put(5,0);spi_write16_blocking(spi0,&word,1);gpio_put(5,1);
}
void audio_init(void){
    spi_init(spi0,10000000);spi_set_format(spi0,16,SPI_CPOL_0,SPI_CPHA_0,SPI_MSB_FIRST);
    gpio_set_function(6,GPIO_FUNC_SPI);gpio_set_function(7,GPIO_FUNC_SPI);
    gpio_init(5);gpio_set_dir(5,GPIO_OUT);gpio_put(5,1);
    alarm_num=(unsigned)hardware_alarm_claim_unused(true);
    unsigned irq=timer_hardware_alarm_get_irq_num(timer_hw,alarm_num);
    irq_set_exclusive_handler(irq,audio_tick);
    irq_set_priority(irq,0xc0);irq_set_enabled(irq,true);
    hw_set_bits(&timer_hw->inte,1u<<alarm_num);
    enabled=true;next_tick=timer_hw->timerawl+80;timer_hw->alarm[alarm_num]=next_tick;
    printf("# AUDIO MCP4822 VoutA / GP5 CS GP6 SCK GP7 MOSI / 12500 Hz / volume %u\n",volume);
}
bool audio_command(const char *line){
    if(!strcmp(line,"MUTE")){muted=true;puts("OK,audio muted");return true;}
    if(!strcmp(line,"UNMUTE")){muted=false;puts("OK,audio enabled");return true;}
    unsigned v;char extra;
    if(!strncmp(line,"VOLUME",6)){
        if(sscanf(line,"VOLUME %u %c",&v,&extra)==1&&v<=100){volume=v;printf("OK,volume=%u\n",v);}
        else puts("ERR,VOLUME requires 0-100");return true;
    }
    return false;
}
