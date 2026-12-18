"""Run the actual driver against simulated SPI and timer registers."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

class AudioHardwareTests(unittest.TestCase):
    def test_alarm_spi_volume_and_mute(self):
        driver = (ROOT/'src/drivers/audio/audio.c').read_text()
        driver = '\n'.join(line for line in driver.splitlines()
                           if not line.startswith(('#include "pico/', '#include "hardware/')))
        prefix = r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#define SPI_CPOL_0 0
#define SPI_CPHA_0 0
#define SPI_MSB_FIRST 0
#define GPIO_FUNC_SPI 1
#define GPIO_OUT 1
static int spi0;
static struct { uint32_t intr,inte,timerawl,alarm[4]; } registers;
#define timer_hw (&registers)
static void (*handler)(void);
static unsigned configured_irq,sck,mosi,cs_low,cs_high,writes;
static uint16_t last_word;
static uint32_t save_and_disable_interrupts(void){return 0;}
static void restore_interrupts(uint32_t x){(void)x;}
static void gpio_put(unsigned gpio,bool high){assert(gpio==5);if(high)cs_high++;else cs_low++;}
static void gpio_init(unsigned gpio){assert(gpio==5);}
static void gpio_set_dir(unsigned gpio,unsigned direction){assert(gpio==5&&direction==GPIO_OUT);}
static void gpio_set_function(unsigned gpio,unsigned function){assert(function==GPIO_FUNC_SPI);if(gpio==6)sck++;else if(gpio==7)mosi++;else assert(0);}
static void spi_init(int spi,unsigned hz){assert(hz==10000000);}
static void spi_set_format(int spi,unsigned bits,unsigned pol,unsigned pha,unsigned order){assert(bits==16&&pol==0&&pha==0&&order==0);}
static void spi_write16_blocking(int spi,const uint16_t *word,unsigned n){assert(n==1&&cs_low==cs_high);last_word=*word;writes++;}
static int hardware_alarm_claim_unused(bool required){assert(required);return 2;}
static unsigned timer_hardware_alarm_get_irq_num(void *timer,unsigned alarm){assert(timer==timer_hw);return 20+alarm;}
static void irq_set_exclusive_handler(unsigned irq,void (*f)(void)){configured_irq=irq;handler=f;}
static void irq_set_priority(unsigned irq,unsigned priority){assert(irq==22&&priority==0xc0);}
static void irq_set_enabled(unsigned irq,bool enabled){assert(irq==22&&enabled);}
static void hw_set_bits(volatile uint32_t *reg,uint32_t bits){*reg|=bits;}
const uint8_t audio_theme[512]={0};
const uint8_t audio_pins[512]={0};
const uint8_t audio_strike[512]={0};
const uint8_t audio_basketball_rim[512]={0};
const uint8_t audio_basketball_swish[512]={0};
const uint8_t audio_cup_pong_success[512]={0};
const uint8_t audio_yeet[512]={0};
'''
        main = r'''
int main(void){
    registers.timerawl=1000;audio_init();
    assert(configured_irq==22&&handler&&registers.inte==4&&registers.alarm[2]==1080);
    assert(sck==1&&mosi==1);audio_play(AUDIO_THEME);
    for(unsigned i=0;i<32;i++){
        registers.timerawl=registers.alarm[2];handler();
        assert(registers.intr==4&&registers.alarm[2]==registers.timerawl+80);
        assert((last_word&0xf000)==0x3000);
    }
    assert(writes==32&&position==32);
    for(unsigned clip=AUDIO_BASKETBALL_RIM;clip<=AUDIO_YEET;clip++){
        audio_play(clip);assert(data==clips[clip].data&&samples==clips[clip].samples&&position==0);
        registers.timerawl=registers.alarm[2];handler();assert(position==1);
    }
    assert(audio_command("MUTE")&&muted);assert(audio_command("UNMUTE")&&!muted);
    assert(audio_command("VOLUME 30")&&volume==30);
    assert(audio_command("VOLUME 101")&&volume==30);
    assert(!audio_command("MENU"));audio_play(AUDIO_SILENT);assert(data==0);
    registers.timerawl+=1000;handler();assert(registers.alarm[2]==registers.timerawl+80);
}
'''
        with tempfile.TemporaryDirectory() as directory:
            base=Path(directory);source=base/'audio.c';source.write_text(prefix+driver+main)
            binary=base/'audio.exe'
            subprocess.run(['cc','-O2','-I'+str(ROOT/'src/drivers/audio'),str(source),'-o',str(binary)],check=True)
            subprocess.run([str(binary)],check=True,capture_output=True)

if __name__=='__main__': unittest.main()
