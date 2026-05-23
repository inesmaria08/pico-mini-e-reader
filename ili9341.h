#ifndef ILI9341_H
#define ILI9341_H

#include <stdint.h>
#include "pico/stdlib.h"
#include "hardware/spi.h"

// Raspberry Pi Pico pin mapping for the display module
#define ILI9341_SCK   18
#define ILI9341_MOSI  19
#define ILI9341_CS    15 
#define ILI9341_DC    20
#define ILI9341_RST   21
#define ILI9341_BL    22

// Screen resolution constants (QVGA standard portrait orientation)
#define ILI9341_WIDTH  240
#define ILI9341_HEIGHT 320

#ifdef __cplusplus
extern "C" {
#endif

// Driver initialization and basic low-level SPI write functions
void ili9341_init(spi_inst_t *spi);
void ili9341_write_cmd(uint8_t cmd);
void ili9341_write_data(uint8_t data);

// Sets the active drawing window constraints on the display matrix
void ili9341_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1);

// Fills the entire canvas with a single RGB565 color block
void ili9341_fill_screen(uint16_t color);

// Text rendering functions with scalable size modes (1, 2, or 3)
void ili9341_draw_glyph(uint16_t x, uint16_t y, uint16_t idx, uint16_t fg, uint16_t bg, uint8_t size_mode);
int ili9341_draw_string(uint16_t x, uint16_t y, const char *str, uint16_t fg, uint16_t bg, uint8_t size_mode);

#ifdef __cplusplus
}
#endif

#endif