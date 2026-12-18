/* Standalone MCP4822 VoutA test: 800 Hz sine, 20 kHz sample rate.
 * No Wi-Fi, VGA, compressed assets, or game code.
 */
#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "hardware/timer.h"
#include "hardware/irq.h"

/* 25 samples/cycle; midpoint 2048, amplitude 1024 (half scale). */
static uint16_t sine[25] = {
    2048,2303,2541,2749,2913,3022,3070,3054,2975,2837,
    2650,2425,2176,1920,1671,1446,1259,1121,1042,1026,
    1074,1183,1347,1555,1793
};
static unsigned alarm_number, sample;
static uint32_t deadline;

static void __not_in_flash_func(tick)(void) {
    gpio_put(2, 1); // Scope timing probe: one pulse per DAC update.
    timer_hw->intr = 1u << alarm_number;
    deadline += 50;
    if ((int32_t)(deadline - timer_hw->timerawl) < 10)
        deadline = timer_hw->timerawl + 50;
    timer_hw->alarm[alarm_number] = deadline;
    // A raw alarm matches equality. Recover if programming missed its target.
    if ((int32_t)(deadline - timer_hw->timerawl) <= 0) {
        deadline = timer_hw->timerawl + 50;
        timer_hw->alarm[alarm_number] = deadline;
    }
    uint16_t word = 0x3000u | sine[sample];
    sample = (sample + 1) % 25;
    gpio_put(5, 0);
    spi_write16_blocking(spi0, &word, 1);
    gpio_put(5, 1);
    gpio_put(2, 0);
}

int main(void) {
    gpio_init(2);
    gpio_set_dir(2, GPIO_OUT);
    gpio_put(2, 0);
    spi_init(spi0, 10000000);
    spi_set_format(spi0, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(6, GPIO_FUNC_SPI);
    gpio_set_function(7, GPIO_FUNC_SPI);
    gpio_init(5);
    gpio_set_dir(5, GPIO_OUT);
    gpio_put(5, 1);
    alarm_number = (unsigned)hardware_alarm_claim_unused(true);
    unsigned irq = timer_hardware_alarm_get_irq_num(timer_hw, alarm_number);
    irq_set_exclusive_handler(irq, tick);
    irq_set_priority(irq, 0); // Highest RP2040 priority for the sample clock.
    irq_set_enabled(irq, true);
    hw_set_bits(&timer_hw->inte, 1u << alarm_number);
    deadline = timer_hw->timerawl + 50;
    timer_hw->alarm[alarm_number] = deadline;
    while (true) tight_loop_contents();
}
