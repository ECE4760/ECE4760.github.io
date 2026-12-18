/*
  Program to test analog front-end when completely assembled

  Flips the 74HC4053 range switch every 3 seconds 
  prints one line: range, raw ADC count, voltage @ node A, estimated input voltage
*/

#include "hardware/gpio.h"
#include "hardware/timer.h"
#include "hardware/adc.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <string.h>
#include "stdlib.h"

#include "pt_cornell_rp2040_v1_4.h"

#define LED_PIN   25
#define ADC_PIN   26
#define ADC_MUX   0

// GPIO wired to 74HC4053 pins 11 and 10
#define RANGE_PIN 15

// Measure with multimeter 
#define VRAIL 3.21f   // measured 3V3 rail
#define VB    1.78f    // measured Vb_lo (U1B pin 7)

static uint16_t adc_val;
static float v_adc;
static float v_in;

// 0 = 2:1 range (GPIO low), 1 = 10:1 range (GPIO high)
static int range_10to1 = 0;   
static int tick = 0;

// ==================================================
// === test thread
// ==================================================
static PT_THREAD (protothread_test(struct pt *pt))
{
    PT_BEGIN(pt);

    while(1) {
        // heartbeat
        gpio_put(LED_PIN, !gpio_get(LED_PIN));

        // flip the range every 3 s (30 x 100 ms)
        tick++;
        if (tick >= 30) {
            tick = 0;
            range_10to1 = !range_10to1;
            gpio_put(RANGE_PIN, range_10to1);
        }

        // read and convert
        adc_val = adc_read();
        v_adc = adc_val * VRAIL / 4096.0f;

        if (range_10to1) {
            // A = 0.1*Vin + 0.9*Vb
            v_in = (v_adc - 0.9f * VB) / 0.1f;
        } else {
            // A = 0.5*Vin + 0.5*Vrail
            v_in = (v_adc - 0.5f * VRAIL) / 0.5f;
        }

        printf("%s   raw: %4u   A: %.3f V   Vin: %.2f V\n",
               range_10to1 ? "10:1" : " 2:1", adc_val, v_adc, v_in);

        PT_YIELD_usec(100000);
    } // END WHILE(1)
    PT_END(pt);
}

// ========================================
// === core 0 main
// ========================================
int main(){
    stdio_init_all();
    printf("\n\rChannel 1 range test\n\r");

    // ADC
    adc_init();
    adc_gpio_init(ADC_PIN);
    adc_select_input(ADC_MUX);

    // heartbeat LED
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    gpio_put(LED_PIN, true);

    // range select, default is 2:1
    gpio_init(RANGE_PIN);
    gpio_set_dir(RANGE_PIN, GPIO_OUT);
    gpio_put(RANGE_PIN, 0);

    pt_add_thread(protothread_test);
    pt_schedule_start;
}
