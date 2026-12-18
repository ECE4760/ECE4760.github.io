// VOLTAGE CHECKS STAGES 1- 5 
// Use  build for the DC checks (GND, midpoint, 3V3) at each hardware stage 

// STAGE 1 - BIAS DIVIDER -  midpoint should measure about 1.83 V
// STAGE 2 - BIAS BUFFER with midpoint tied to non-inverting input (output tied to inverting)
//           - ouptut should measure ~1.83 V
// STAGE 3 - SIGNAL BUFFER & ANTI-ALIAS FILTER with signal tied to non-inverting, inverting tied to output 
//           - 10k/10k midpoint as input should print 2048, 3V3 should print 4095, GND should print 0
// STAGE 4 - 2:1 INPUT DIVIDER: SIGNAL BUFFER & ANTI-ALIAS FILTER with non-inverting connected to 910k/910k divider, one divider tied to 3V3, other to IN
//           -  IN tied to GND -> 1.65 V @ node A, IN to 1.5 V battery -> A @ 2.4 V, Vin = 2 × (A − 1.65) ≈ 1.5 V
// STAGE 5 - 10:1 INPUT DIVIDER: replace 910k tied to 3V3 with 100k tied to bias buffer output 
//           - IN to GND -> 1.65 V @ A, IN on 5 V (USB) -> 2.15 V, Vin = 10 × (2.15 − 1.65) ≈ 5 V 

#include "hardware/gpio.h"
#include "hardware/timer.h"
#include "hardware/adc.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <string.h>
#include "stdlib.h"

// ==========================================
// === protothreads globals
// ==========================================
// protothreads header
#include "pt_cornell_rp2040_v1_4.h"

#define LED_PIN 25
#define ADC_PIN 26
#define ADC_MUX 0

static uint16_t adc_val;
static float voltage;

// ==================================================
// === toggle25 thread
// ==================================================
//
static PT_THREAD (protothread_toggle25(struct pt *pt))
{
    PT_BEGIN(pt);

    while(1) {
        // toggle gpio 25
        gpio_put(LED_PIN, !gpio_get(LED_PIN));

        // Read the ADC
        adc_val = adc_read();
        voltage = adc_val * 3.3f / 4096.0f;

        // Print raw count and voltage on one line
        printf("ADC raw: %u   V: %.3f\n", adc_val, voltage);

        // Yield
        PT_YIELD_usec(100000);
    } // END WHILE(1)
    // every thread ends with PT_END(pt);
    PT_END(pt);
} // end blink thread

// ========================================
// === core 0 main
// ========================================
int main(){
    //===  start the serial i/o ==================
    stdio_init_all();
    // announce the threader version on system reset
    // if there is a serial terminal attached
    printf("\n\rProtothreads RP2350 v1.4\n\r");

    // Setup the ADC
    adc_init();
    adc_gpio_init(ADC_PIN);
    adc_select_input(ADC_MUX);

    // set up LED gpio 25
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    gpio_put(LED_PIN, true);

    // === config threads ========================
    pt_add_thread(protothread_toggle25);

    // === initalize the scheduler ===============
    pt_schedule_start;
} // end main
