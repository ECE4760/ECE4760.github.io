/* =======================================================================================
 * pad.c  - STICK CONTROLLER: thumbstick + 3 buttons 
 * ---------------------------------------------------------------------------------------
 * It runs no game itself: it joins the console's Wi-Fi ("PicoConsole") and sends its stick and
 * buttons 100 times a second. 
 * ======================================================================================= */

// pico basics
#include "pico/stdlib.h"

// wi-fi chip driver
#include "pico/cyw43_arch.h"

// red button (GP17) sends BT_18: OK / item / quick attack
#define CTL_PIN_B18 17

// blue button (GP18) sends BT_16: drift / heavy attack
#define CTL_PIN_B16 18

// black button (GP16) sends BT_17: shield / BACK
#define CTL_PIN_B17 16

// the thumbstick has no push switch (pause / quit is the PAUSE button on the console)
#define CTL_PIN_SW  -1

// thumbstick x on GP26 (ADC0)
#define CTL_PIN_X   26

// thumbstick y on GP27 (ADC1)
#define CTL_PIN_Y   27

// the console link (joins the network, reads the stick and buttons, sends them)
#include "controller_link.h"

// ====================== MAIN ===================================

int main(void) {
    
    // USB serial for debug messages
    stdio_init_all();

    // start the Wi-Fi chip; blink nothing and stop if it fails
    if (cyw43_arch_init()) { printf("# Wi-Fi chip failed\n"); while (true) tight_loop_contents(); }

    // become a STICK controller (no game page of its own); don't touch the stick now: its center is measured
    ctl_begin(CTL_STICK, false);

    // forever
    while (true) {
        
        // keep the link going: hello, stick + buttons, the console's answers, LED
        ctl_poll();

        // 1 ms between rounds
        sleep_ms(1);
    }
}
