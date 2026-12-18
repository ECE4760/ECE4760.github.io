#include <stdio.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/sync.h"
#include "hardware/irq.h"
#include <stdint.h>
// Our assembled programs:
// Each gets the name <pio_filename.pio.h>
#include "hsync.pio.h"
#include "vsync.pio.h"
#include "rgb.pio.h"
// Header file
#include "vga16_graphics_v3.h"
// Font files
#include "font_glcd.c"
#include "font_ascii_characters.h"
#include "font_rom_237_brl4.h"
#include "font_Arial_round_16x24.h"
#include "font_Grotesk16x32.h"
#include "font_Tiny8.h"
#include <string.h>

/*
===================================================================================
Some of the source code is derived from Adafruit GFX library:
Software License Agreement (BSD License)

Copyright (c) 2012 Adafruit Industries.  All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

- Redistributions of source code must retain the above copyright notice,
  this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
===================================================================================
Many of these fonts were taken from
http://www.rinkydinkelectronics.com/r_fonts.php
The page Font license:
All fonts on this page are considered Public Domain. This means that
you are free to use them as you see fit in any project, commercial or not.
Commercial projects will still need a commercial license for any libraries used.
====================================================================================
- GPIO 16 ---> VGA Hsync
- GPIO 17 ---> VGA Vsync
- GPIO 18 ---> VGA Green lo-bit --> 470 ohm resistor -->  VGA_Green
- GPIO 19 ---> VGA Green hi_bit --> 330 ohm resistor -->  VGA_Green
- GPIO 20 ---> 330 ohm resistor ---> VGA-Blue
- GPIO 21 ---> 330 ohm resistor ---> VGA-Red
- RP2040 GND ---> VGA-GND

New text commands are re-entrant
DrawPixel is faster
*/

// VGA timing constants
#define H_ACTIVE 655   // (active + frontporch - 1) - one cycle delay for mov
#define V_ACTIVE 479   // (active - 1)
#define RGB_ACTIVE 319 // UNCHANGED: RGB PIO still outputs two physical 4-bit pixels per byte

// Length of the pixel array, and number of DMA transfers
#define VGA_BUFFER_COUNT 76800 // 640 * 480 / 4 (four 2-bit palette indices per byte) //CHANGED: 640*480/4 = 76800, not 640*480/2 = 153600 (for 4 pixels per byte)

// Added in for computations for 4bits sent to PIO (keeping that logic while pursuing 2b color)
#define VGA2_ROW_BYTES 160    // 640 pixels / 4
#define VGA_RGB_ROW_BYTES 320 // original 4-bit RGB DMA stream: 2 pixels/byte
#define VGA2_CHUNK_LINES 8
#define VGA2_CHUNKS_PER_FRAME (480 / VGA2_CHUNK_LINES)
#define VGA_RGB_CHUNK_BYTES (VGA_RGB_ROW_BYTES * VGA2_CHUNK_LINES)
#if (480 % VGA2_CHUNK_LINES) != 0
#error "480 must be divisible by VGA2_CHUNK_LINES"
#endif

// ===============================
// !!!=========================!!!
// Define exactly ONE of
// DOUBLE_BUFFER_60, DOUBLE_BUFFER_30, DOUBLE_BUFFER_NONE
// Double-buffered!
// Turn off second buffer to save memory on RP2040.
// =============================
#define DOUBLE_BUFFER_60
// #define DOUBLE_BUFFER_30
// #define DOUBLE_BUFFER_NONE
#ifndef DOUBLE_BUFFER_60
#error "2-bit VGA driver currently supports the original 60fps double-buffered mode only"
#endif
// !!!~=========================!!!
// ===============================

// Two *compressed* framebuffers: each pixel takes just two bits.
// The physical RGB PIO still receives the original 4-bit values from a small
// double-buffered scanline-expansion staging area.

// Each buffer holds 640*480/4 = 76800 bytes, which is allowing for 1/2 as many Bytes towards Memory as before (got 2seconds before, now should get 4 seconds of audio storage in RAM)
unsigned char vga_buffer_0[VGA_BUFFER_COUNT];
unsigned char vga_buffer_1[VGA_BUFFER_COUNT];
char *current_draw_buffer;
static unsigned char *vga_display_buffer;

// Each expansion buffer holds only 8 scanlines, not a third entire frame.
static unsigned char vga_rgb_chunk[2][VGA_RGB_CHUNK_BYTES] __attribute__((aligned(4)));
static uint16_t vga_expansion_lut[256]; // 512B: 4 palette pixels -> 2 physical RGB bytes

// Two ping-pong DMA channels chain directly in hardware so no CPU interrupt
// can introduce a gap between scanline blocks. Their IRQs only refill the
// freed buffer and rearm the finished channel for the next chain trigger.
static int vga_rgb_dma_channel[2];
static unsigned int vga_dma_chunk_by_slot[2];

volatile int start_flag = 0;
int buffer_type = 1; // 60fps double-buffered

// Physical color mapping: 0,3,8,F are the same physical RGB colors as the original 4-bit driver for the 2-bit indices
static const uint8_t vga_physical_color[4] = {0x0, 0x3, 0x8, 0xF}; // Based on orginal colors 4bit addresses (Black first (0), Green 3rd (3), Red 8th (8), White 15th (F)) --> 0,3,8,F

// Lookup table for expanding 4 palette pixels (2 bits each) for PIO into 2 physical RGB bytes (4 bits each)
static void vga_init_expansion_lut(void)
{
  // Given a set of 8 bits (packed) and 256 possible combos of said bits, use the lookup table to expand the 4 pixels (2 bits each) into 2 physical RGB bytes (4 bits each)
  for (unsigned int packed = 0; packed < 256; ++packed)
  {
    // Bitwise AND the packed with 3 (as look at lowest two bits), the two bits = COLOR index (0-3) then project that by shifting left by 4 for the next pixel (4 bits/pixel), then 8 for the next, then 12 for the last pixel. Then use that index to look up the physical color (0,3,8,F) and store that in the expansion LUT
    vga_expansion_lut[packed] =
        ((uint16_t)vga_physical_color[(packed >> 0) & 3]) | // First 2 bits of packed (bits 0 and 1) ->
        ((uint16_t)vga_physical_color[(packed >> 2) & 3] << 4) |
        ((uint16_t)vga_physical_color[(packed >> 4) & 3] << 8) |
        ((uint16_t)vga_physical_color[(packed >> 6) & 3] << 12);
  }
}

// Use the lookup table to expand framebuffer data
static void __not_in_flash_func(vga_expand_chunk)(unsigned slot, unsigned chunk, const unsigned char *frame)
// slot: Which temporary buffer to fill: 0 or 1
// chunk: Which 8-line chunk of the frame to expand: 0-59
// frame: Pointer to the compressed 2-bit framebuffer to read from
{
  const unsigned char *src = frame + chunk * VGA2_CHUNK_LINES * VGA2_ROW_BYTES;
  unsigned char *dst = vga_rgb_chunk[slot];
  for (unsigned i = 0; i < VGA2_CHUNK_LINES * VGA2_ROW_BYTES; ++i)
  {
    uint16_t expanded = vga_expansion_lut[src[i]];
    dst[2 * i] = (uint8_t)expanded;
    dst[2 * i + 1] = (uint8_t)(expanded >> 8);
  }
}

static inline void vga_rearm_channel(unsigned slot)
{
  int ch = vga_rgb_dma_channel[slot];
  dma_channel_set_read_addr(ch, vga_rgb_chunk[slot], false);
  dma_channel_set_trans_count(ch, VGA_RGB_CHUNK_BYTES, false);
  // The other channel starts this one automatically when its DMA completes.
}

// Called once per eight active lines. Hardware has ALREADY chained to the
// other channel, so the RGB FIFO continues receiving bytes without an IRQ gap.
static void __not_in_flash_func(vga_rgb_dma_irq)(void)
{
  for (unsigned slot = 0; slot < 2; ++slot)
  {
    const int ch = vga_rgb_dma_channel[slot];
    if (!dma_channel_get_irq1_status(ch))
      continue;
    dma_channel_acknowledge_irq1(ch);

    const unsigned finished_chunk = vga_dma_chunk_by_slot[slot];
    unsigned next_chunk;
    const unsigned char *source;

    if (finished_chunk == VGA2_CHUNKS_PER_FRAME - 1)
    {
      // The other channel has started sending the NEXT frame's chunk 0.
      // Swap just once per frame, immediately after the last frame DMA.
      unsigned char *old_display = vga_display_buffer;
      vga_display_buffer = (unsigned char *)current_draw_buffer;
      current_draw_buffer = (char *)old_display;
      start_flag = 1;
      next_chunk = 1;
      source = vga_display_buffer;
    }
    else if (finished_chunk == VGA2_CHUNKS_PER_FRAME - 2)
    {
      // This slot's next turn is chunk 0 of the upcoming frame.
      // Its source is the frame the drawing thread is finishing.
      next_chunk = 0;
      source = (const unsigned char *)current_draw_buffer;
    }
    else
    {
      next_chunk = finished_chunk + 2;
      source = vga_display_buffer;
    }

    // Only refill this staging buffer after DMA finished reading it.
    vga_expand_chunk(slot, next_chunk, source);
    vga_dma_chunk_by_slot[slot] = next_chunk;
    vga_rearm_channel(slot);
  }
}

// For drawLine
#define swap(a, b) \
  {                \
    short t = a;   \
    a = b;         \
    b = t;         \
  }

// For writing text -- obsolete!
#define tabspace 4 // number of spaces for a tab

// For accessing the font librarys in flash memory
#define pgm_read_byte(addr) (*(const unsigned char *)(addr))
#define pgm_read_short(addr) (*(const unsigned short *)(addr))

// For drawing characters -- obsolete!
unsigned short cursor_y, cursor_x, textsize;
char textcolor, textbgcolor, wrap;

// Screen width/height
#define _width 640
#define _height 480

void initVGA(void)
{
  PIO pio = pio0;
  uint hsync_offset = pio_add_program(pio, &hsync_program);
  uint vsync_offset = pio_add_program(pio, &vsync_program);
  uint rgb_offset = pio_add_program(pio, &rgb_program);
  const uint hsync_sm = 0;
  const uint vsync_sm = 1;
  const uint rgb_sm = 2;
  pio_sm_claim(pio, hsync_sm);
  pio_sm_claim(pio, vsync_sm);
  pio_sm_claim(pio, rgb_sm);

  // Exact same PIO programs, clock divisions, PIO counters, physical pins.
  hsync_program_init(pio, hsync_sm, hsync_offset, HSYNC);
  vsync_program_init(pio, vsync_sm, vsync_offset, VSYNC);
  rgb_program_init(pio, rgb_sm, rgb_offset, LO_GRN);

  vga_display_buffer = vga_buffer_0;
  current_draw_buffer = (char *)vga_buffer_1;
  start_flag = 0;
  vga_init_expansion_lut();
  vga_expand_chunk(0, 0, vga_display_buffer);
  vga_expand_chunk(1, 1, vga_display_buffer);
  vga_dma_chunk_by_slot[0] = 0;
  vga_dma_chunk_by_slot[1] = 1;

  vga_rgb_dma_channel[0] = dma_claim_unused_channel(true);
  vga_rgb_dma_channel[1] = dma_claim_unused_channel(true);

  // The two channels immediately chain into each other in HARDWARE.
  // This removes critical RGB-stream continuity from interrupt latency.
  for (unsigned slot = 0; slot < 2; ++slot)
  {
    dma_channel_config c = dma_channel_get_default_config(vga_rgb_dma_channel[slot]);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, DREQ_PIO0_TX2);
    channel_config_set_chain_to(&c, vga_rgb_dma_channel[slot ^ 1]);
    dma_channel_configure(vga_rgb_dma_channel[slot], &c,
                          &pio->txf[rgb_sm], vga_rgb_chunk[slot],
                          VGA_RGB_CHUNK_BYTES, false);
    dma_channel_acknowledge_irq1(vga_rgb_dma_channel[slot]);
    dma_channel_set_irq1_enabled(vga_rgb_dma_channel[slot], true);
  }

  // Must own DMA_IRQ_1. If the application uses this IRQ elsewhere, a
  // shared handler is required; no other DMA_IRQ_1 client was in the VGA code.
  irq_set_exclusive_handler(DMA_IRQ_1, vga_rgb_dma_irq);
  // Audio timer IRQ stays at its normal higher priority than VGA DMA IRQ.
  irq_set_priority(DMA_IRQ_1, 0xc0);
  irq_set_enabled(DMA_IRQ_1, true);

  pio_sm_put_blocking(pio, hsync_sm, H_ACTIVE);
  pio_sm_put_blocking(pio, vsync_sm, V_ACTIVE);
  pio_sm_put_blocking(pio, rgb_sm, RGB_ACTIVE);
  pio_enable_sm_mask_in_sync(pio,
                             (1u << hsync_sm) | (1u << vsync_sm) | (1u << rgb_sm));
  dma_start_channel_mask(1u << vga_rgb_dma_channel[0]);
}

/////////////////////////////////////////////////////////////////////////////////////////////////////
// ============================== Drawing routines  =================================================
/////////////////////////////////////////////////////////////////////////////////////////////////////

// A function for drawing a pixel with a specified color.
// Note that because information is passed to the PIO state machines through
// a DMA channel, we only need to modify the contents of the array and the
// pixels will be automatically updated on the screen.
void drawPixel(short x, short y, char color)
{
  if (x < 0 || x >= _width || y < 0 || y >= _height)
    return;
  unsigned char *dst = (unsigned char *)current_draw_buffer + VGA2_ROW_BYTES * y + ((unsigned)x >> 2);
  unsigned shift = ((unsigned)x & 3u) * 2u;
  unsigned char mask = (unsigned char)(3u << shift);
  *dst = (unsigned char)((*dst & ~mask) | (((unsigned char)color & 3u) << shift));
}

// Check status of neighbors
int checkNeighbors(short x, short y)
{
  char *draw_loc = (current_draw_buffer + ((640 * y + x) >> 1));

  return (isAlive(x - 1, y - 1) + isAlive(x, y - 1) + isAlive(x + 1, y - 1) +
          isAlive(x - 1, y) + isAlive(x + 1, y) +
          isAlive(x - 1, y + 1) + isAlive(x, y + 1) + isAlive(x + 1, y + 1));
}

// VGA routine to draw a cell
void drawCell(short x, short y, char color)
{

  drawPixel(x << 1, y << 1, color);
  drawPixel((x << 1) + 1, (y << 1), color);
  drawPixel((x << 1), (y << 1) + 1, color);
  drawPixel((x << 1) + 1, (y << 1) + 1, color);
}

// Check if alive
int isAlive(short x, short y)
{
  return (readPixel(x << 1, y << 1) & 1);
}

// vertical line
void drawVLine(short x, short y, short h, char color)
{
  for (short i = y; i < (y + h); i++)
  {
    drawPixel(x, i, color);
  }
}

// horizontal line
// note that this function draws using drawPiexl AND
// directly hitting the buffer memory for speed
void drawHLine(int x, int y, int w, char color)
{
  if (y < 0 || y >= _height || w <= 0 || x >= _width)
    return;
  if (x < 0)
  {
    w += x;
    x = 0;
  }
  if (w <= 0)
    return;
  if (w > _width - x)
    w = _width - x;
  int end_x = x + w;

  while (x < end_x && (x & 3))
  {
    drawPixel(x++, y, color);
  }
  int full_bytes = (end_x - x) >> 2;
  if (full_bytes)
  {
    unsigned char c = (unsigned char)color & 3u;
    memset((unsigned char *)current_draw_buffer + y * VGA2_ROW_BYTES + (x >> 2),
           (int)(c * 0x55u), (size_t)full_bytes);
    x += full_bytes * 4;
  }
  while (x < end_x)
    drawPixel(x++, y, color);
}

// general line drawing
// Bresenham's algorithm - thx wikipedia and thx Bruce!
void drawLine(short x0, short y0, short x1, short y1, char color)
{
  /* Draw a straight line from (x0,y0) to (x1,y1) with given color
   * Parameters:
   *      x0: x-coordinate of starting point of line. The x-coordinate of
   *          the top-left of the screen is 0. It increases to the right.
   *      y0: y-coordinate of starting point of line. The y-coordinate of
   *          the top-left of the screen is 0. It increases to the bottom.
   *      x1: x-coordinate of ending point of line. The x-coordinate of
   *          the top-left of the screen is 0. It increases to the right.
   *      y1: y-coordinate of ending point of line. The y-coordinate of
   *          the top-left of the screen is 0. It increases to the bottom.
   *      color: 3-bit color value for line
   */
  short steep = abs(y1 - y0) > abs(x1 - x0);
  if (steep)
  {
    swap(x0, y0);
    swap(x1, y1);
  }

  if (x0 > x1)
  {
    swap(x0, x1);
    swap(y0, y1);
  }

  short dx, dy;
  dx = x1 - x0;
  dy = abs(y1 - y0);

  short err = dx / 2;
  short ystep;

  if (y0 < y1)
  {
    ystep = 1;
  }
  else
  {
    ystep = -1;
  }

  for (; x0 <= x1; x0++)
  {
    if (steep)
    {
      drawPixel(y0, x0, color);
    }
    else
    {
      drawPixel(x0, y0, color);
    }
    err -= dy;
    if (err < 0)
    {
      y0 += ystep;
      err += dx;
    }
  }
}

// Draw a rectangle
void drawRect(short x, short y, short w, short h, char color)
{
  /* Draw a rectangle outline with top left vertex (x,y), width w
   * and height h at given color
   * Parameters:
   *      x:  x-coordinate of top-left vertex. The x-coordinate of
   *          the top-left of the screen is 0. It increases to the right.
   *      y:  y-coordinate of top-left vertex. The y-coordinate of
   *          the top-left of the screen is 0. It increases to the bottom.
   *      w:  width of the rectangle
   *      h:  height of the rectangle
   *      color:  16-bit color of the rectangle outline
   * Returns: Nothing
   */
  drawHLine(x, y, w, color);
  drawHLine(x, y + h - 1, w, color);
  drawVLine(x, y, h, color);
  drawVLine(x + w - 1, y, h, color);
}

void drawCircle(short x0, short y0, short r, char color)
{
  /* Draw a circle outline with center (x0,y0) and radius r, with given color
   * Parameters:
   *      x0: x-coordinate of center of circle. The top-left of the screen
   *          has x-coordinate 0 and increases to the right
   *      y0: y-coordinate of center of circle. The top-left of the screen
   *          has y-coordinate 0 and increases to the bottom
   *      r:  radius of circle
   *      color: 16-bit color value for the circle. Note that the circle
   *          isn't filled. So, this is the color of the outline of the circle
   * Returns: Nothing
   */
  short f = 1 - r;
  short ddF_x = 1;
  short ddF_y = -2 * r;
  short x = 0;
  short y = r;

  drawPixel(x0, y0 + r, color);
  drawPixel(x0, y0 - r, color);
  drawPixel(x0 + r, y0, color);
  drawPixel(x0 - r, y0, color);

  while (x < y)
  {
    if (f >= 0)
    {
      y--;
      ddF_y += 2;
      f += ddF_y;
    }
    x++;
    ddF_x += 2;
    f += ddF_x;

    drawPixel(x0 + x, y0 + y, color);
    drawPixel(x0 - x, y0 + y, color);
    drawPixel(x0 + x, y0 - y, color);
    drawPixel(x0 - x, y0 - y, color);
    drawPixel(x0 + y, y0 + x, color);
    drawPixel(x0 - y, y0 + x, color);
    drawPixel(x0 + y, y0 - x, color);
    drawPixel(x0 - y, y0 - x, color);
  }
}

void drawCircleHelper(short x0, short y0, short r, unsigned char cornername, char color)
{
  // Helper function for drawing circles and circular objects
  short f = 1 - r;
  short ddF_x = 1;
  short ddF_y = -2 * r;
  short x = 0;
  short y = r;

  while (x < y)
  {
    if (f >= 0)
    {
      y--;
      ddF_y += 2;
      f += ddF_y;
    }
    x++;
    ddF_x += 2;
    f += ddF_x;
    if (cornername & 0x4)
    {
      drawPixel(x0 + x, y0 + y, color);
      drawPixel(x0 + y, y0 + x, color);
    }
    if (cornername & 0x2)
    {
      drawPixel(x0 + x, y0 - y, color);
      drawPixel(x0 + y, y0 - x, color);
    }
    if (cornername & 0x8)
    {
      drawPixel(x0 - y, y0 + x, color);
      drawPixel(x0 - x, y0 + y, color);
    }
    if (cornername & 0x1)
    {
      drawPixel(x0 - y, y0 - x, color);
      drawPixel(x0 - x, y0 - y, color);
    }
  }
}

// ==================================================
// int sqrt from https://github.com/chmike/fpsqrt/blob/master/fpsqrt.c
int32_t sqrt_i32(int32_t v)
{
  uint32_t b = 1 << 30, q = 0, r = v;
  while (b > r)
    b >>= 2;
  while (b > 0)
  {
    uint32_t t = q + b;
    q >>= 1;
    if (r >= t)
    {
      r -= t;
      q += b;
    }
    b >>= 2;
  }
  return q;
}
// =============================
// fill a circle
// uses simple (but fast) sqrt algorithm
void fillCircle(short x0, short y0, short r, char color)
{
  // adding r here just makes a better fit
  int r2 = r * r + r;
  if ((y0 - r < 0) || (y0 + r > 479))
    return;
  for (int i = 0; i <= r; i++)
  {
    // adding 2 seems to make the circle more symmetric
    int dx = sqrt_i32(r2 - i * i);
    // drawHLine(int x, int y, int w, char color)
    drawHLine(x0 - dx, y0 + (i), 2 * dx, color);
    drawHLine(x0 - dx, y0 - (i), 2 * dx, color);
  }
}
// ==================================================
// depricated
// void fillCircle(short x0, short y0, short r, char color) {
// /* Draw a filled circle with center (x0,y0) and radius r, with given color
//  * Parameters:
//  *      x0: x-coordinate of center of circle. The top-left of the screen
//  *          has x-coordinate 0 and increases to the right
//  *      y0: y-coordinate of center of circle. The top-left of the screen
//  *          has y-coordinate 0 and increases to the bottom
//  *      r:  radius of circle
//  *      color: 16-bit color value for the circle
//  * Returns: Nothing
//  */

//   drawVLine(x0, y0-r, 2*r+1, color);
//   fillCircleHelper(x0, y0, r, 3, 0, color);
// }

void fillCircleHelper(short x0, short y0, short r, unsigned char cornername, short delta, char color)
{
  // Helper function for drawing filled circles
  short f = 1 - r;
  short ddF_x = 1;
  short ddF_y = -2 * r;
  short x = 0;
  short y = r;

  while (x < y)
  {
    if (f >= 0)
    {
      y--;
      ddF_y += 2;
      f += ddF_y;
    }
    x++;
    ddF_x += 2;
    f += ddF_x;

    if (cornername & 0x1)
    {
      drawVLine(x0 + x, y0 - y, 2 * y + 1 + delta, color);
      drawVLine(x0 + y, y0 - x, 2 * x + 1 + delta, color);
    }
    if (cornername & 0x2)
    {
      drawVLine(x0 - x, y0 - y, 2 * y + 1 + delta, color);
      drawVLine(x0 - y, y0 - x, 2 * x + 1 + delta, color);
    }
  }
}

// Draw a rounded rectangle
void drawRoundRect(short x, short y, short w, short h, short r, char color)
{
  /* Draw a rounded rectangle outline with top left vertex (x,y), width w,
   * height h and radius of curvature r at given color
   * Parameters:
   *      x:  x-coordinate of top-left vertex. The x-coordinate of
   *          the top-left of the screen is 0. It increases to the right.
   *      y:  y-coordinate of top-left vertex. The y-coordinate of
   *          the top-left of the screen is 0. It increases to the bottom.
   *      w:  width of the rectangle
   *      h:  height of the rectangle
   *      color:  16-bit color of the rectangle outline
   * Returns: Nothing
   */
  // smarter version
  drawHLine(x + r, y, w - 2 * r, color);         // Top
  drawHLine(x + r, y + h - 1, w - 2 * r, color); // Bottom
  drawVLine(x, y + r, h - 2 * r, color);         // Left
  drawVLine(x + w - 1, y + r, h - 2 * r, color); // Right
  // draw four corners
  drawCircleHelper(x + r, y + r, r, 1, color);
  drawCircleHelper(x + w - r - 1, y + r, r, 2, color);
  drawCircleHelper(x + w - r - 1, y + h - r - 1, r, 4, color);
  drawCircleHelper(x + r, y + h - r - 1, r, 8, color);
}

// =================================================
void fillRoundRect(short x, short y, short w, short h, short r, char color)
{
  // smarter version
  fillRect(x, y + r, w, h - 2 * r, color);
  fillRect(x + r, y, w - 2 * r, r, color);
  fillRect(x + r, y + h - r, w - 2 * r, r, color);

  // draw four corners
  fillCircle(x + w - r, y + r, r - 1, color);
  fillCircle(x + r, y + r, r - 1, color);
  fillCircle(x + w - r, y + h - r, r - 1, color);
  fillCircle(x + r, y + h - r, r - 1, color);
}

// // =================================================
// // Fill a rounded rectangle
// void fillRoundRect(short x, short y, short w, short h, short r, char color) {
//   // smarter version
//   fillRect(x+r, y, w-2*r, h, color);

//   // draw four corners
//   fillCircleHelper(x+w-r-1, y+r, r, 1, h-2*r-1, color);
//   fillCircleHelper(x+r    , y+r, r, 2, h-2*r-1, color);
// }

// fill a rectangle
void fillRect(short x, short y, short w, short h, char color)
{
  /* Draw a filled rectangle with starting top-left vertex (x,y),
   *  width w and height h with given color
   * Parameters:
   *      x:  x-coordinate of top-left vertex; top left of screen is x=0
   *              and x increases to the right
   *      y:  y-coordinate of top-left vertex; top left of screen is y=0
   *              and y increases to the bottom
   *      w:  width of rectangle
   *      h:  height of rectangle
   *      color:  3-bit color value
   * Returns:     Nothing
   */
  if ((y + h - 1) >= _height)
    h = _height - y - 1;

  for (int j = y; j < (y + h); j++)
  {
    drawHLine(x, j, w, color);
  }
}

/////////////////////////////////////////////////////////////////////
// copied with minor mods from
// https://ece4760.github.io/Projects/Fall2023/av522_dy245/code.html
/////////////////////////////////////////////////////////////////////
// Draw a filled triangle
// uses top-right rasterization rule to leave no holes between triangles
// (see https://en.wikipedia.org/wiki/Rasterisation)
void fillTri(float x0, float y0, float x1, float y1, float x2, float y2, char color)
{
  //
  // sort verts so y0 <= y1 <= y2 (p0 = top, p1 = middle, p2 = bottom)
  if (y1 < y0)
  {
    swap(x0, x1);
    swap(y0, y1);
  }
  if (y2 < y0)
  {
    swap(x0, x2);
    swap(y0, y2);
  }
  if (y2 < y1)
  {
    swap(x1, x2);
    swap(y1, y2);
  }

  // calculate slopes of each edge, in fix15 (don't divide by 0)
  float dxdy_01 = y1 == y0 ? 0 : (x1 - x0) / (y1 - y0);
  float dxdy_02 = y2 == y0 ? 0 : (x2 - x0) / (y2 - y0);
  float dxdy_12 = y2 == y1 ? 0 : (x2 - x1) / (y2 - y1);
  // same for z
  // s15x16 dzdy_01 = y1 == y0 ? 0 : divs15x16(int_to_s15x16(z1 - z0), y1 - y0);
  // s15x16 dzdy_02 = y2 == y0 ? 0 : divs15x16(int_to_s15x16(z2 - z0), y2 - y0);
  // s15x16 dzdy_12 = y2 == y1 ? 0 : divs15x16(int_to_s15x16(z2 - z1), y2 - y1);

  // figure out whether p1 is on the left or right side of the triangle
  bool flat_top = (y0 == y1);
  bool flat_bottom = (y1 == y2);
  bool p1_is_left = flat_top ? (x0 > x1) : (dxdy_02 > dxdy_01);

  // starting at p0, we draw horizontal scanlines (from x_left to x_right, at height y)
  float x_left = x0;
  float x_right = x0;
  float y = y0;

  // similarly, we have interpolators for z coordinates
  // s15x16 z_left = int_to_s15x16(z0) + zeropt5;
  // s15x16 z_right = int_to_s15x16(z0) + zeropt5;

  // x_left and x_right are moved based on slopes of left/right edges
  float dx_left, dx_right;
  float dz_left, dz_right;
  if (p1_is_left)
  {
    dx_left = dxdy_01;
    dx_right = dxdy_02;
    // dz_left = dzdy_01;
    // dz_right = dzdy_02;
  }
  else
  {
    dx_left = dxdy_02;
    dx_right = dxdy_01;
    // dz_left = dzdy_02;
    // dz_right = dzdy_01;
  }

// macro function to move the scanline down, and update its endpoints
#define moveScanline()   \
  {                      \
    y += 1;              \
    x_left += dx_left;   \
    x_right += dx_right; \
  }
  //z_left += dz_left;\
   // z_right += dz_right;\
  }

  // draw top half of triangle; skipped for flat top case
  while (y < y1)
  {
    // drawScanline((short)fix2int15(y), (short)fix2int15(x_left), (short)fix2int15(x_right), z_left, z_right, color);
    drawHLine((int)(x_left), (int)(y), abs((int)(x_right - x_left)), color);

    moveScanline();
  }

  // flat bottom triangles skip the rest
  if (flat_bottom)
    return;

  // reconfigure one end of the scanline so it goes from p1 to p2
  if (p1_is_left)
  {
    x_left = x1;
    dx_left = dxdy_12;
    // z_left = int2fix15(z1) + zeropt5;
    // dz_left = dzdy_12;
  }
  else
  {
    x_right = x1;
    dx_right = dxdy_12;
    // z_right = int2fix15(z1) + zeropt5;
    // dz_right = dzdy_12;
  }

  // draw horizontal line through p1 (middle)
  // drawScanline((short)fix2int15(y), (short)fix2int15(x_left), (short)fix2int15(x_right), z_left, z_right, color);
  drawHLine((int)(x_left), (int)(y), (int)(x_right - x_left), color);
  // draw bottom half of triangle; skipped for flat bottom case
  while (y < y2)
  {
    moveScanline();
    // drawScanline((short)fix2int15(y), (short)fix2int15(x_left), (short)fix2int15(x_right), z_left, z_right, color);
    drawHLine((int)(x_left), (int)(y), (int)(x_right - x_left), color);
  }
}

// =============================================
// end copied code
// =============================================
// application builds an array of
// short point_list[numlines][2]

// multiline draw
void drawMultiLine(int num_lines, short point_list[][2], char color)
{
  for (int i = 1; i < num_lines; i++)
  {
    drawLine(point_list[i - 1][0], point_list[i - 1][1], point_list[i][0], point_list[i][1], color);
  }
}

// === text stuff ===========================
// NOTE!!!
// depricated
// do not USE these, they are NOT re-entrant .
// see below for the new text routines
// the OLDER implementation is here for back compatabioity
// Draw a character
void drawChar(short x, short y, unsigned char c, char color, char bg, unsigned char size)
{
  char i, j;
  if ((x >= _width) ||            // Clip right
      (y >= _height) ||           // Clip bottom
      ((x + 6 * size - 1) < 0) || // Clip left
      ((y + 8 * size - 1) < 0))   // Clip top
    return;

  for (i = 0; i < 6; i++)
  {
    unsigned char line;
    if (i == 5)
      line = 0x0;
    else
      line = pgm_read_byte(font + (c * 5) + i);
    for (j = 0; j < 8; j++)
    {
      if (line & 0x1)
      {
        if (size == 1) // default size
          drawPixel(x + i, y + j, color);
        else
        { // big size
          fillRect(x + (i * size), y + (j * size), size, size, color);
        }
      }
      else if (bg != color)
      {
        if (size == 1) // default size
          drawPixel(x + i, y + j, bg);
        else
        { // big size
          fillRect(x + i * size, y + j * size, size, size, bg);
        }
      }
      line >>= 1;
    }
  }
}
// depricated
inline void setCursor(short x, short y)
{
  /* Set cursor for text to be printed
   * Parameters:
   *      x = x-coordinate of top-left of text starting
   *      y = y-coordinate of top-left of text starting
   * Returns: Nothing
   */
  cursor_x = x;
  cursor_y = y;
}
// depricated
inline void setTextSize(unsigned char s)
{
  /*Set size of text to be displayed
   * Parameters:
   *      s = text size (1 being smallest)
   * Returns: nothing
   */
  textsize = (s > 0) ? s : 1;
}
// depricated
inline void setTextColor(char c)
{
  // For 'transparent' background, we'll set the bg
  // to the same as fg instead of using a flag
  textcolor = textbgcolor = c;
}
// depricated
inline void setTextColor2(char c, char b)
{
  /* Set color of text to be displayed
   * Parameters:
   *      c = 16-bit color of text
   *      b = 16-bit color of text background
   */
  textcolor = c;
  textbgcolor = b;
}
// depricated
inline void setTextWrap(char w)
{
  wrap = w;
}

// depricated
void tft_write(unsigned char c)
{
  if (c == '\n')
  {
    cursor_y += textsize * 8;
    cursor_x = 0;
  }
  else if (c == '\r')
  {
    // skip em
  }
  else if (c == '\t')
  {
    int new_x = cursor_x + tabspace;
    if (new_x < _width)
    {
      cursor_x = new_x;
    }
  }
  else
  {
    drawChar(cursor_x, cursor_y, c, textcolor, textbgcolor, textsize);
    cursor_x += textsize * 6;
    if (wrap && (cursor_x > (_width - textsize * 6)))
    {
      cursor_y += textsize * 8;
      cursor_x = 0;
    }
  }
}
// depricated
inline void writeString(char *str)
{
  /* Print text onto screen
   * Call tft_setCursor(), tft_setTextColor(), tft_setTextSize()
   *  as necessary before printing
   */
  while (*str)
  {
    tft_write(*str++);
  }
}

//=================================================
// added 10/16/2023 brl4
// depricated
inline void setTextColorBig(char color, char background)
{
  /* Set color of text to be displayed
   * Parameters:
   *      color = 16-bit color of text
   *      b = 16-bit color of text background
   *      background ==-1 means trasnparten background
   */
  textcolor = color;
  textbgcolor = background;
}
//=================================================
// added 10/11/2023 brl4
// Draw a character
// depricated
void drawCharBig(short x, short y, unsigned char c, char color, char bg)
{
  char i, j;
  unsigned char line;
  for (i = 0; i < 15; i++)
  {
    line = pgm_read_byte(bigFont + ((int)c * 16) + i);
    for (j = 0; j < 8; j++)
    {
      if (line & 0x80)
      {
        drawPixel(x + j, y + i, color);
      }
      else if (bg != color)
      {
        drawPixel(x + j, y + i, bg);
      }
      line <<= 1;
    }
  }
}
// depricated
inline void writeStringBig(char *str)
{
  /* Print text onto screen
   * Call tft_setCursor(), tft_setTextColorBig()
   *  as necessary before printing
   */
  while (*str)
  {
    char c = *str++;
    drawCharBig(cursor_x, cursor_y, c, textcolor, textbgcolor);
    cursor_x += 8;
  }
}
// depricated
inline void writeStringBold(char *str)
{
  /* Print text onto screen
   * Call tft_setCursor(), tft_setTextColorBig()
   *  as necessary before printing
   */
  /* Print text onto screen
   * Call tft_setCursor(), tft_setTextColor(), tft_setTextSize()
   *  as necessary before printing
   */
  char temp_bg;
  temp_bg = textbgcolor;
  while (*str)
  {
    char c = *str++;
    drawChar(cursor_x, cursor_y, c, textcolor, textbgcolor, textsize);
    drawChar(cursor_x + 1, cursor_y, c, textcolor, textcolor, textsize);
    cursor_x += 7 * textsize;
  }
  textbgcolor = temp_bg;
}

// ===============================================
// Re-entrant text -- >>USE THESE!<<
//
// //GLCD font Adafruit and Hunter
// returns num chars drawn
// Write a bitmap row. Top bit (bit width-1) is the leftmost pixel.
// A full 4-pixel byte is written directly when 4-pixel aligned. Otherwise
// drawPixel masks the neighboring pixels, including at 2-pixel text offsets.
static inline void vga2_draw_bits(int x, int y, uint32_t bits,
                                  int width, char fg, char bg)
{
  if (y < 0 || y >= _height)
    return;
  if (x >= 0 && x + width <= _width && (x & 3) == 0 && (width & 3) == 0)
  {
    unsigned char *dst = (unsigned char *)current_draw_buffer + y * VGA2_ROW_BYTES + (x >> 2);
    const unsigned char f = (unsigned char)fg & 3u;
    const unsigned char b = (unsigned char)bg & 3u;
    for (int k = 0; k < width; k += 4)
    {
      unsigned nibble = (bits >> (width - k - 4)) & 15u;
      dst[k >> 2] = (unsigned char)(((nibble & 8u) ? f : b) |
                                    (((nibble & 4u) ? f : b) << 2) |
                                    (((nibble & 2u) ? f : b) << 4) |
                                    (((nibble & 1u) ? f : b) << 6));
    }
  }
  else
  {
    for (int k = 0; k < width; k++)
    {
      drawPixel((short)(x + k), (short)y,
                (bits & (1u << (width - 1 - k))) ? fg : bg);
    }
  }
}

int drawTextGLCD(short x, short y, char *str, char color, char bgcolor)
{
  if (x < 0 || y < 0 || y > 470)
    return 0;
  x &= ~1; // retain original 4-bit text behavior: odd x rounds down
  int count = 0;
  while (*str)
  {
    if (x + 6 > 639)
      return count;
    unsigned char c = (unsigned char)*str++;
    unsigned char col[5];
    for (int j = 0; j < 5; j++)
      col[j] = pgm_read_byte(font + c * 5 + j);
    for (int row = 0; row < 8; row++)
    {
      uint32_t bits = 0;
      for (int j = 0; j < 5; j++)
      {
        bits |= ((uint32_t)((col[j] >> row) & 1u)) << (5 - j);
      }
      vga2_draw_bits(x, y + row, bits, 6, color, bgcolor);
    }
    x += 6;
    count++;
  }
  return count;
}

int drawTextAscii(short x, short y, char *str, char color, char bgcolor)
{
  if (x < 0 || y < 0 || y > 470)
    return 0;
  x &= ~1; // retain original 4-bit text behavior: odd x rounds down
  int count = 0;
  while (*str)
  {
    if (x + 6 > 639)
      return count;
    unsigned char c = (unsigned char)*str++;
    for (int row = 0; row < 7; row++)
    {
      unsigned char line = pgm_read_byte(asciifont + c * 7 + row);
      vga2_draw_bits(x, y + row, line >> 2, 6, color, bgcolor);
    }
    x += 6;
    count++;
  }
  return count;
}

int drawTextTiny8(short x, short y, char *str, char color, char bgcolor)
{
  if (x < 0 || y < 0 || y > 470)
    return 0;
  x &= ~1; // retain original 4-bit text behavior: odd x rounds down
  int count = 0;
  while (*str)
  {
    if (x + 8 > 639)
      return count;
    unsigned char c = (unsigned char)*str++ - 32;
    for (int row = 0; row < 8; row++)
    {
      unsigned char line = pgm_read_byte(TinyFont + c * 8 + row);
      vga2_draw_bits(x, y + row, line, 8, color, bgcolor);
    }
    x += 8;
    count++;
  }
  return count;
}

int drawTextVGA437(short x, short y, char *str, char color, char bgcolor)
{
  if (x < 0 || y < 0 || x > 630 || y > 463)
    return 0;
  x &= ~1; // retain original 4-bit text behavior: odd x rounds down
  int count = 0;
  while (*str)
  {
    if (x + 8 > 639)
      return count;
    unsigned char c = (unsigned char)*str++;
    for (int row = 0; row < 16; row++)
    {
      unsigned char line = pgm_read_byte(bigFont + c * 16 + row);
      vga2_draw_bits(x, y + row, line, 8, color, bgcolor);
    }
    x += 8;
    count++;
  }
  return count;
}

int drawTextArial24(short x, short y, char *str, char color, char bgcolor)
{
  if (x < 0 || y < 0 || y > 455)
    return 0;
  x &= ~1; // retain original 4-bit text behavior: odd x rounds down
  int count = 0;
  while (*str)
  {
    if (x + 16 > 639)
      return count;
    unsigned char c = (unsigned char)*str++ - 32;
    for (int row = 0; row < 24; row++)
    {
      int i = c * 48 + 2 * row;
      uint32_t bits = ((uint32_t)pgm_read_byte(Arial_round_16x24 + i) << 8) | pgm_read_byte(Arial_round_16x24 + i + 1);
      vga2_draw_bits(x, y + row, bits, 16, color, bgcolor);
    }
    x += 16;
    count++;
  }
  return count;
}

int drawTextGrotesk32(short x, short y, char *str, char color, char bgcolor)
{
  if (x < 0 || y < 0 || y > 447)
    return 0;
  x &= ~1; // retain original 4-bit text behavior: odd x rounds down
  int count = 0;
  while (*str)
  {
    if (x + 16 > 639)
      return count;
    unsigned char c = (unsigned char)*str++ - 32;
    for (int row = 0; row < 31; row++)
    { // preserve original 31-row rendering
      int i = c * 64 + 2 * row;
      uint32_t bits = ((uint32_t)pgm_read_byte(Grotesk16x32 + i) << 8) | pgm_read_byte(Grotesk16x32 + i + 1);
      vga2_draw_bits(x, y + row, bits, 16, color, bgcolor);
    }
    x += 16;
    count++;
  }
  return count;
}
// ======================================================
// depricated
// !!!Dont use!!!!!! slow and is superceeded by Tiny8
void drawBoldTextGLCD(short x, short y, char *str, char textcolor, char textbgcolor, char size)
{
  char temp_bg;
  temp_bg = textbgcolor;
  while (*str)
  {
    char c = *str++;
    drawChar(x, y, c, textcolor, textbgcolor, size);
    drawChar(x + 1, y, c, textcolor, textcolor, size);
    x += 7 * size;
  }
  textbgcolor = temp_bg;
}

// /////////////////////////////////////////////
// Fast erase functions
// NOTE that there is NO RANGE check on these funcitons
// They will clobber memory if x,y falls outside
// the vga display boundaries (0,0) to (640,480)
void clearRect(short x1, short y1, short x2, short y2, short c)
{
  if (y1 < 0)
    y1 = 0;
  if (y2 > _height)
    y2 = _height;
  if (y2 <= y1 || x2 <= x1)
    return;
  for (int y = y1; y < y2; y++)
    drawHLine(x1, y, x2 - x1, (char)c);
}

void clearLowFrame(short top, short c)
{
  if (top < 0)
    top = 0;
  if (top >= _height)
    return;
  unsigned char packed = ((unsigned char)c & 3u) * 0x55u;
  memset((unsigned char *)current_draw_buffer + VGA2_ROW_BYTES * top, packed, VGA_BUFFER_COUNT - VGA2_ROW_BYTES * top);
}

void clearRegion(short y1, short y2, short c)
{
  if (y1 < 0)
    y1 = 0;
  if (y2 > _height)
    y2 = _height;
  if (y2 <= y1)
    return;
  unsigned char packed = ((unsigned char)c & 3u) * 0x55u;
  memset((unsigned char *)current_draw_buffer + VGA2_ROW_BYTES * y1, packed, VGA2_ROW_BYTES * (y2 - y1));
}

// Keep the existing API. Each copy transfers exactly one compressed frame.
void copy_buffer0to1(void)
{
  memcpy(vga_buffer_1, vga_buffer_0, VGA_BUFFER_COUNT);
}
void copy_buffer1to0(void)
{
  memcpy(vga_buffer_0, vga_buffer_1, VGA_BUFFER_COUNT);
}
void copy_buffer_to_other(void)
{
  if ((unsigned char *)current_draw_buffer == vga_buffer_1)
    memcpy(vga_buffer_0, vga_buffer_1, VGA_BUFFER_COUNT);
  else
    memcpy(vga_buffer_1, vga_buffer_0, VGA_BUFFER_COUNT);
}

int draw_start_signal(void)
{
  if (start_flag == 1)
  {
    start_flag = 0;
    return 1;
  }
  return 0;
}

int get_buffer_type(void) { return buffer_type; }

short readPixel(short x, short y)
{
  if (x < 0 || x >= _width || y < 0 || y >= _height)
    return BLACK;
  unsigned char packed = ((unsigned char *)current_draw_buffer)
      [VGA2_ROW_BYTES * y + ((unsigned)x >> 2)];
  return (short)((packed >> (((unsigned)x & 3u) * 2u)) & 3u);
}

///////////////////////////////////////////////
void crosshair(short x, short y, short c)
{
  drawPixel(x, y, c);
  drawPixel(x - 1, y, c);
  drawPixel(x + 1, y, c);
  drawPixel(x, y - 1, c);
  drawPixel(x, y + 1, c);
  drawPixel(x - 2, y, c);
  drawPixel(x + 2, y, c);
  drawPixel(x, y - 2, c);
  drawPixel(x, y + 2, c);
}

///////////////////////////////////////////////