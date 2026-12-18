//ground-station entry point: core 0 runs networking/input; core 1 draws the VGA display.
#include "app/app.h"
#include "app/input.h"
#include "app/input_source.h"
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "wireless/radio.h"
#include "drivers/audio/audio.h"
#include "drivers/vga/vga16_graphics_v3.h"

int main(void) {
    //use the clock expected by the VGA scanout and initialize shared application state.
    set_sys_clock_khz(150000,true);
    stdio_init_all();
    mutex_init(&app_lock);
    initVGA();
    audio_init();
    app_input_init(time_us_64());
    //start scanout before Wi-Fi claims PIO/DMA resources.
    bowl_game_reset(&app.game);
    app.sensor_ok=false;app.view=HOME_VIEW;app.state=SENSOR_ERROR;app.tuning=bowl_defaults();
    //rendering runs independently so menus and animations can update alongside network polling.
    multicore_launch_core1(app_render_loop);
    if(!radio_init(true))panic("Ground Wi-Fi init failed");
    healthy=false;
    mutex_enter_blocking(&app_lock);
    app.sensor_ok=healthy;app.state=healthy?NEED_CAL:SENSOR_ERROR;
    mutex_exit(&app_lock);
    char input[128];unsigned used=0;bool overflow=false,last_cr=false,connected_before=false,pending=false;
    while(true) {
        //show terminal help on connection, deferring it while a capture is in progress.
        bool connected=stdio_usb_connected();if(connected&&!connected_before)pending=true;connected_before=connected;
        if(pending&&connected&&app.state!=RECORDING&&app.state!=COUNTDOWN){app_help();pending=false;}
        //limit serial work per pass so a stream of text cannot monopolize the network loop.
        //accumulate a full line; accept CR/LF, backspace, and reject oversized commands.
        for(int n=0;n<32;n++) {
            int c=getchar_timeout_us(0);if(c==PICO_ERROR_TIMEOUT)break;
            if(c=='\n'&&last_cr){last_cr=false;continue;}
            last_cr=c=='\r';
            if(c=='\r'||c=='\n') {
                if(!overflow){input[used]=0;if(!audio_command(input))app_command(input);}used=0;overflow=false;
            } else if(c==8||c==127){if(used)used--;}
            else if(used<sizeof(input)-1)input[used++]=(char)c;
            else overflow=true;
        }
        //receive controller results, update sound cues, then advance menus and game input.
        source_poll();
        audio_update();
        app_update_input(time_us_64());
        sleep_us(500);
    }
}
