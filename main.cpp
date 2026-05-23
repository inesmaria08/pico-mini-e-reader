#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h> 
#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "hardware/pwm.h"
#include "hardware/adc.h"
#include "pico/bootrom.h"
#include "ff.h"
#include "tf_card.h"
#include "ili9341.h"

// Pins and Layout Configuration
#define BTN_DOWN     7   // Navigation: Down in menu / Next page in reader
#define BTN_UP       8   // Navigation: Up in menu / Prev page in reader
#define LCD_CS_PIN   15  // Chip Select for the ILI9341 screen
#define SD_CS_PIN    17  // Chip Select for the MicroSD card module
#define LDR_PIN      26  // Photoresistor analog input (ADC channel 0)
#define ILI9341_BL   22  // Hardware PWM pin hooked to display backlight

#define MAX_FILES    20  // Max number of .txt files cached from SD root
#define NAME_LEN     64  // Safe buffer size for filenames
#define MAX_PAGES    500 // Page stack array size limit
#define MODE_MENU    0   // UI State: File browser catalog
#define MODE_READER  1   // UI State: eBook text view

#define COLOR_RED    0xF800
#define COLOR_YELLOW 0xFFE0

// 5-Way UI Color Themes System
enum Themes { THEME_BLACK = 0, THEME_GREEN, THEME_PINK, THEME_CREAM, THEME_WHITE };
int current_theme = THEME_BLACK;

// Color registers loaded dynamically by active theme layout
uint16_t active_bg_menu     = 0x18C3; 
uint16_t active_bg_reader   = 0x18C3;
uint16_t active_color_text  = 0xFFFF; 
uint16_t active_color_gray  = 0x7BEF; 
uint16_t active_color_gold  = 0xFEAC; 
uint16_t active_select_bg   = 0x2945; 
uint16_t active_select_text = 0xFFFF;

bool force_full_redraw = true; // Set to true to wipe screen on state transitions

// Triggered on long press UP inside menu to cycle color profiles
void toggle_theme() {
    current_theme = (current_theme + 1) % 5;
    
    if (current_theme == THEME_BLACK) {
        // Theme 1: Default Dark Mode
        active_bg_menu     = 0x18C3; 
        active_bg_reader   = 0x18C3;
        active_color_text  = 0xFFFF; 
        active_color_gray  = 0x7BEF; 
        active_color_gold  = 0xFEAC; 
        active_select_bg   = 0x2945; 
        active_select_text = 0xFFFF;
    } 
    else if (current_theme == THEME_GREEN) {
        // Theme 2: Terminal vibe
        active_bg_menu     = 0x0000; 
        active_bg_reader   = 0x0000;
        active_color_text  = 0x07E0; 
        active_color_gray  = 0x03E0; 
        active_color_gold  = 0x07FF; 
        active_select_bg   = 0x0200; 
        active_select_text = 0x07E0; 
    } 
    else if (current_theme == THEME_PINK) {
        // Theme 3: Pastel Pink
        active_bg_menu     = 0xFED5; 
        active_bg_reader   = 0xFED5;
        active_color_text  = 0x4804; 
        active_color_gray  = 0x9B10; 
        active_color_gold  = 0xC00C; 
        active_select_bg   = 0xF3CD; 
        active_select_text = 0xFFFF; 
    } 
    else if (current_theme == THEME_CREAM) {
        // Theme 4: Sepia/Book paper look
        active_bg_menu     = 0xFFFA; 
        active_bg_reader   = 0xFFFA;
        active_color_text  = 0x1800; 
        active_color_gray  = 0x8410; 
        active_color_gold  = 0x9200; 
        active_select_bg   = 0xE6F3; 
        active_select_text = 0x1800;
    } 
    else if (current_theme == THEME_WHITE) {
        // Theme 5: Standard High-Contrast Light Mode
        active_bg_menu     = 0xFFFF; 
        active_bg_reader   = 0xFFFF;
        active_color_text  = 0x0000; 
        active_color_gray  = 0x52AA; 
        active_color_gold  = 0x101F; 
        active_select_bg   = 0xDEDB; 
        active_select_text = 0x0000;
    }
    force_full_redraw = true;
}

// Global Buffers and Handles
char file_names[MAX_FILES][NAME_LEN];
uint32_t page_stack[MAX_PAGES]; // Maps file offsets (bytes) for pagination tracking
int total_files = 0;
int selected_index = 0;
int app_mode = MODE_MENU;
int current_page = 0;
int current_font_size = 1; 
char current_book[NAME_LEN];
FIL c_file;
FATFS fs;

uint8_t global_brightness = 100;
int menu_start_index = 0; // Viewport anchor point for the file menu scroll window

// Adjusts screen brightness via Pico hardware PWM duty cycle
void set_backlight_brightness(uint8_t percentage) {
    if (percentage > 100) {
        percentage = 100;
    }
    uint slice = pwm_gpio_to_slice_num(ILI9341_BL);
    gpio_set_function(ILI9341_BL, GPIO_FUNC_PWM);
    pwm_set_chan_level(slice, pwm_gpio_to_channel(ILI9341_BL), (uint16_t)((percentage * 65535) / 100));
}

// Custom line parser: skips Windows '\r' bugs and extracts clean chunks from SD card
char* manual_fgets(char* str, int num, FIL* fil) {
    int i = 0;
    char c;
    UINT br;
    while (i < num - 1) {
        if (f_read(fil, &c, 1, &br) != FR_OK || br == 0) {
            break;
        }
        if (c == '\r') {
            continue; // Avoid text positioning glitching caused by '\r'
        }
        str[i++] = c;
        if (c == '\n') {
            break;
        }
    }
    str[i] = '\0';
    return (i > 0) ? str : NULL;
}

// Drops a tiny save file on the SD to remember what page we left off
void save_bookmark(const char* book, int page) {
    FIL f_sav;
    char name[NAME_LEN + 10];
    char buf[12];
    snprintf(name, sizeof(name), ".%s.sv", book);
    gpio_put(LCD_CS_PIN, 1);
    gpio_put(SD_CS_PIN, 0); // Activate SD chip select only
    if (f_open(&f_sav, name, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        int len = snprintf(buf, sizeof(buf), "%d", page);
        UINT bw;
        f_write(&f_sav, buf, len, &bw);
        f_close(&f_sav);
    }
    gpio_put(SD_CS_PIN, 1);
}

// Looks up progress on storage when launching a text file
int load_bookmark(const char* book) {
    FIL f_sav;
    char name[NAME_LEN + 10];
    char buf[12];
    snprintf(name, sizeof(name), ".%s.sv", book);
    int p = 0;
    gpio_put(LCD_CS_PIN, 1);
    gpio_put(SD_CS_PIN, 0); // Activate SD chip select only
    if (f_open(&f_sav, name, FA_READ) == FR_OK) {
        UINT br;
        if (f_read(&f_sav, buf, sizeof(buf)-1, &br) == FR_OK) {
            buf[br] = '\0';
            p = atoi(buf);
        }
        f_close(&f_sav);
    }
    gpio_put(SD_CS_PIN, 1);
    return p;
}

// Fast rect fill routine mapping pixels directly into the display window
void ili9341_fill_rect_hardware(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color) {
    if (x >= ILI9341_WIDTH || y >= ILI9341_HEIGHT || w == 0 || h == 0) {
        return;
    }
    if ((x + w) > ILI9341_WIDTH) {
        w = ILI9341_WIDTH - x;
    }
    if ((y + h) > ILI9341_HEIGHT) {
        h = ILI9341_HEIGHT - y;
    }

    ili9341_set_window(x, y, x + w - 1, y + h - 1);
    uint32_t total_pixels = (uint32_t)w * h;
    uint8_t buffer_color[] = {(uint8_t)(color >> 8), (uint8_t)color};
    gpio_put(ILI9341_DC, 1); 
    gpio_put(LCD_CS_PIN, 0);
    for (uint32_t i = 0; i < total_pixels; i++) {
        spi_write_blocking(spi0, buffer_color, 2);
    }
    gpio_put(LCD_CS_PIN, 1);
}

// Core text rendering engine: handles word wraps and prevents text overlapping artifacts
void display_page() {
    char line[128];
    char head[64];
    int y = (current_font_size == 1 ? 25 : 35);
    int char_height = (current_font_size == 1 ? 10 : (current_font_size == 2 ? 14 : 18));
    int row_height = char_height + (4 * current_font_size);
    
    if (force_full_redraw) {
        ili9341_fill_screen(active_bg_reader);
        force_full_redraw = false;
    } else {
        ili9341_fill_rect_hardware(0, y, ILI9341_WIDTH, 290 - y, active_bg_reader);
    }
    
    snprintf(head, sizeof(head), "P.%d | Sz:%d", current_page + 1, current_font_size);
    ili9341_draw_string(10, 5, head, active_color_gold, active_bg_reader, 1);
    
    f_lseek(&c_file, page_stack[current_page]);
    int max_chars = (current_font_size == 1 ? 38 : (current_font_size == 2 ? 28 : 20));
    
    while (y < 290) {
        uint32_t line_start_pos = f_tell(&c_file);
        if (!manual_fgets(line, sizeof(line), &c_file)) {
            break;
        }
        
        line[strcspn(line, "\r\n")] = '\0';
        int len = strlen(line);
        if (len == 0) {
            y += row_height;
            continue;
        }
        
        int pos = 0;
        bool page_full = false;
        
        while (pos < len) {
            if (y >= 290) {
                page_full = true;
                break;
            }
            int chunk_bytes = 0;
            int counted_chars = 0;
            int last_space_bytes = -1;
            
            // Safe multi-byte traversal loop protecting Romanian UTF-8 character arrays (ș, ț, ă, etc)
            while (pos + chunk_bytes < len && counted_chars < max_chars) {
                unsigned char cb = line[pos + chunk_bytes];
                if (cb == ' ') {
                    last_space_bytes = chunk_bytes;
                }
                if ((cb & 0xC0) != 0x80) {
                    counted_chars++; 
                }
                chunk_bytes++;
                while (pos + chunk_bytes < len && ((line[pos + chunk_bytes] & 0xC0) == 0x80)) {
                    chunk_bytes++;
                }
            }
            
            int actual_bytes = chunk_bytes;
            // Smart wrap break structure preventing chopped word artifacts at borders
            if (pos + actual_bytes < len && last_space_bytes > 0) {
                actual_bytes = last_space_bytes + 1;
            }
            
            char temp = line[pos + actual_bytes];
            line[pos + actual_bytes] = '\0';
            ili9341_draw_string(10, y, &line[pos], active_color_text, active_bg_reader, current_font_size);
            y += row_height;
            
            line[pos + actual_bytes] = temp;
            pos += actual_bytes;
            while (pos < len && line[pos] == ' ') {
                pos++;
            }
        }
        
        // STREAM REWIND LOGIC: If page limits cut text mid-paragraph, rewind file offset to last cleanly printed character
        if (page_full) {
            f_lseek(&c_file, line_start_pos + pos);
            break;
        }
    }
    if (!f_eof(&c_file) && current_page < MAX_PAGES - 1) {
        page_stack[current_page + 1] = f_tell(&c_file);
    }
    save_bookmark(current_book, current_page);
}

// Parses and caches offsets sequentially to resume from an existing reading bookmark location
void open_book(const char* name) {
    gpio_put(LCD_CS_PIN, 1);
    gpio_put(SD_CS_PIN, 0);
    f_mount(&fs, "", 1);
    if (f_open(&c_file, name, FA_READ) == FR_OK) {
        strncpy(current_book, name, NAME_LEN - 1);
        app_mode = MODE_READER;
        force_full_redraw = true;
        int target = load_bookmark(name);
        current_page = 0;
        page_stack[0] = 0;
        if (target > 0) {
            ili9341_fill_screen(active_bg_reader);
            ili9341_draw_string(10, 150, "Reluare lectura...", active_color_gold, active_bg_reader, 1);
            int max_chars = (current_font_size == 1 ? 38 : (current_font_size == 2 ? 28 : 20));
            int char_height = (current_font_size == 1 ? 10 : (current_font_size == 2 ? 14 : 18));
            int row_height = char_height + (4 * current_font_size);
            char d[512];
            while (current_page < target) {
                int ys = (current_font_size == 1 ? 25 : 35);
                f_lseek(&c_file, page_stack[current_page]);
                while (ys < 290) {
                    uint32_t line_start_pos = f_tell(&c_file);
                    if (!manual_fgets(d, sizeof(d), &c_file)) {
                        break;
                    }
                    d[strcspn(d, "\r\n")] = '\0';
                    int len = strlen(d);
                    if (len == 0) {
                        ys += row_height;
                        continue;
                    }
                    int pos = 0;
                    bool page_full = false;
                    while (pos < len) {
                        if (ys >= 290) {
                            page_full = true;
                            break;
                        }
                        int chunk_bytes = 0;
                        int counted_chars = 0;
                        int last_space_bytes = -1;
                        while (pos + chunk_bytes < len && counted_chars < max_chars) {
                            unsigned char cb = d[pos + chunk_bytes];
                            if (cb == ' ') {
                                last_space_bytes = chunk_bytes;
                            }
                            if ((cb & 0xC0) != 0x80) {
                                counted_chars++;
                            }
                            chunk_bytes++;
                            while (pos + chunk_bytes < len && ((d[pos + chunk_bytes] & 0xC0) == 0x80)) {
                                chunk_bytes++;
                            }
                        }
                        int actual_bytes = chunk_bytes;
                        if (pos + actual_bytes < len && last_space_bytes > 0) {
                            actual_bytes = last_space_bytes + 1;
                        }
                        ys += row_height;
                        pos += actual_bytes;
                        while (pos < len && d[pos] == ' ') {
                            pos++;
                        }
                    }
                    if (page_full) {
                        f_lseek(&c_file, line_start_pos + pos);
                        break;
                    }
                }
                current_page++;
                page_stack[current_page] = f_tell(&c_file);
                if (f_eof(&c_file)) {
                    break;
                }
            }
        }
        display_page();
    }
}

// Scans root directory for compatible .txt files to parse into the list
void populate_list() {
    gpio_put(LCD_CS_PIN, 1);
    gpio_put(SD_CS_PIN, 1);
    gpio_put(SD_CS_PIN, 0); 
    DIR d;
    FILINFO f;
    total_files = 0;
    f_mount(&fs, "", 1);
    if (f_opendir(&d, "/") == FR_OK) {
        while (total_files < MAX_FILES && f_readdir(&d, &f) == FR_OK && f.fname[0]) {
            if (f.fname[0] != '.' && (strstr(f.fname, ".txt") || strstr(f.fname, ".TXT"))) {
                strncpy(file_names[total_files++], f.fname, NAME_LEN - 1);
            }
        }
        f_closedir(&d);
    }
    gpio_put(SD_CS_PIN, 1); 
}

// Renders the library menu with viewport scrolling and multi-line rounded boxes
void draw_menu() {
    if (force_full_redraw) {
        ili9341_fill_screen(active_bg_menu);
        force_full_redraw = false;
    }
    ili9341_draw_string(10, 10, "BIBLIOTECA:", active_color_gold, active_bg_menu, 1);
    
    int current_y = 40;
    for (int i = menu_start_index; i < total_files; i++) {
        int lines = (strlen(file_names[i]) + 34) / 35; 
        int item_h = (lines * 10) + 5;
        
        if (current_y + item_h > 290) {
            break;
        }
        
        if (i == selected_index) {
            uint16_t select_bg   = active_select_bg; 
            uint16_t select_text = active_select_text;             
            ili9341_fill_rect_hardware(4,  current_y - 2,  ILI9341_WIDTH - 8,  1,          select_bg);
            ili9341_fill_rect_hardware(2,  current_y - 1,  ILI9341_WIDTH - 4,  1,          select_bg);
            ili9341_fill_rect_hardware(1,  current_y,      ILI9341_WIDTH - 2,  item_h - 4, select_bg);
            ili9341_fill_rect_hardware(2,  current_y + item_h - 4, ILI9341_WIDTH - 4,  1,          select_bg);
            ili9341_fill_rect_hardware(4,  current_y + item_h - 3, ILI9341_WIDTH - 8,  1,          select_bg);
            
            ili9341_draw_string(5, current_y, "->", COLOR_RED, select_bg, 1);
            ili9341_draw_string(25, current_y, file_names[i], select_text, select_bg, 1);
        } else {
            ili9341_fill_rect_hardware(0, current_y - 2, ILI9341_WIDTH, item_h, active_bg_menu);
            
            ili9341_draw_string(5, current_y, "  ", active_bg_menu, active_bg_menu, 1);
            ili9341_draw_string(25, current_y, file_names[i], active_color_gray, active_bg_menu, 1);
        }
        current_y += item_h;
    }    
    if (current_y < 295) {
        ili9341_fill_rect_hardware(0, current_y, ILI9341_WIDTH, 295 - current_y, active_bg_menu);
    }
}

int main() {
    stdio_init_all();
    sleep_ms(2000);
    printf("=== PICO EBOOK READER ===\n");

    adc_init();
    adc_gpio_init(LDR_PIN);
    adc_select_input(0);
    
    // Configure buttons with input direction and pullups
    gpio_init(BTN_UP);
    gpio_set_dir(BTN_UP, GPIO_IN);
    gpio_pull_up(BTN_UP);
    
    gpio_init(BTN_DOWN);
    gpio_set_dir(BTN_DOWN, GPIO_IN);
    gpio_pull_up(BTN_DOWN);
    
    // Hardware control lines setup
    gpio_init(LCD_CS_PIN);
    gpio_set_dir(LCD_CS_PIN, GPIO_OUT);
    gpio_put(LCD_CS_PIN, 1);
    
    gpio_init(SD_CS_PIN);
    gpio_set_dir(SD_CS_PIN, GPIO_OUT);
    gpio_put(SD_CS_PIN, 1);
    
    gpio_init(ILI9341_DC);
    gpio_set_dir(ILI9341_DC, GPIO_OUT);
    
    gpio_init(ILI9341_RST);
    gpio_set_dir(ILI9341_RST, GPIO_OUT);
    
    gpio_init(ILI9341_BL);
    gpio_set_dir(ILI9341_BL, GPIO_OUT);
    gpio_put(ILI9341_BL, 1);
    
    // SPI set at 12MHz - keeps signals reliable on long/messy breadboard wires
    spi_init(spi0, 12 * 1000 * 1000);
    gpio_set_function(18, GPIO_FUNC_SPI);
    gpio_set_function(19, GPIO_FUNC_SPI);
    gpio_set_function(16, GPIO_FUNC_SPI);
    
    ili9341_init(spi0);
    
    // Initialize PWM engine for screen brightness management
    gpio_set_function(ILI9341_BL, GPIO_FUNC_PWM);
    uint slice_num = pwm_gpio_to_slice_num(ILI9341_BL);
    pwm_config config = pwm_get_default_config();
    pwm_config_set_wrap(&config, 65535);
    pwm_init(slice_num, &config, true);
    
    set_backlight_brightness(100);
    
    ili9341_fill_screen(active_bg_reader);
    ili9341_draw_string(5, 150, "Initializing SD...", active_color_gold, active_bg_reader, 1);
    sleep_ms(1500);
    
    pico_fatfs_spi_config_t cfg = {spi0, CLK_SLOW_DEFAULT, CLK_FAST_DEFAULT, 16, 17, 18, 19, true};
    pico_fatfs_set_config(&cfg);
    
    populate_list();
    force_full_redraw = true;
    draw_menu();
    
    uint32_t last_text_time = 0;
    
    while (true) {
        // 1. Hardware Auto-Brightness Process (Fast execution)
        uint16_t raw = adc_read();
        float normalized = (float)raw / 4095.0f;
        // Non-linear sqrt lookup adjustment to better match human eye light perception curves
        uint8_t brightness = (uint8_t)(sqrtf(normalized) * 100.0f);
        
        if (brightness < 5) {
            brightness = 5;
        }
        if (brightness > 100) {
            brightness = 100;
        }
        
        if (brightness != global_brightness) {
            global_brightness = brightness;
            set_backlight_brightness(global_brightness);
        }
        
        // 2. Screen Text Display Refresh (Slower execution at 300ms to avoid flicker)
        if (app_mode == MODE_MENU && (time_us_32() - last_text_time > 300000)) {
            last_text_time = time_us_32();
            char br_text[20];
            snprintf(br_text, sizeof(br_text), "LUMINA: %d%% ", global_brightness);
            ili9341_draw_string(5, 300, br_text, COLOR_YELLOW, active_bg_menu, 1);
        }
        
        // 3. User Input Control with Built-in Debounce and Long Press Tracking
        if (app_mode == MODE_MENU) {
            if (gpio_get(BTN_UP) == 0) {
                uint32_t t = time_us_32();
                bool lp = false;
                while (gpio_get(BTN_UP) == 0) {
                    if (time_us_32() - t > 1000000) {
                        lp = true;
                        break;
                    } 
                    tight_loop_contents();
                }
                if (lp) { 
                    toggle_theme();
                    draw_menu(); 
                }
                else if (total_files > 0) { 
                    selected_index = (selected_index - 1 + total_files) % total_files; 
                    
                    // Sliding Viewport logic: shifts rows smoothly when navigating off-screen lists
                    if (selected_index < menu_start_index) {
                        menu_start_index = selected_index;
                        force_full_redraw = true;
                    }
                    while (true) {
                        int test_y = 40;
                        bool fits = true;
                        for (int i = menu_start_index; i <= selected_index; i++) {
                            int lines = (strlen(file_names[i]) + 34) / 35;
                            int item_h = (lines * 10) + 5;
                            if (test_y + item_h > 290) {
                                fits = false;
                                break;
                            }
                            test_y += item_h;
                        }
                        if (fits || menu_start_index >= selected_index) {
                            break;
                        }
                        menu_start_index++;
                        force_full_redraw = true;
                    }
                    draw_menu(); 
                }
                sleep_ms(200);
            }
            if (gpio_get(BTN_DOWN) == 0) {
                uint32_t t = time_us_32();
                bool lp = false;
                while (gpio_get(BTN_DOWN) == 0) {
                    if (time_us_32() - t > 800000) {
                        lp = true;
                        break;
                    }
                    tight_loop_contents();
                }
                if (lp) {
                    open_book(file_names[selected_index]);
                    while (gpio_get(BTN_DOWN) == 0) {
                        tight_loop_contents();
                    }
                } else if (total_files > 0) { 
                    selected_index = (selected_index + 1) % total_files; 
                    
                    if (selected_index < menu_start_index) {
                        menu_start_index = selected_index;
                        force_full_redraw = true;
                    }
                    while (true) {
                        int test_y = 40;
                        bool fits = true;
                        for (int i = menu_start_index; i <= selected_index; i++) {
                            int lines = (strlen(file_names[i]) + 34) / 35;
                            int item_h = (lines * 10) + 5;
                            if (test_y + item_h > 290) {
                                fits = false;
                                break;
                            }
                            test_y += item_h;
                        }
                        if (fits || menu_start_index >= selected_index) {
                            break;
                        }
                        menu_start_index++;
                        force_full_redraw = true;
                    }
                    draw_menu(); 
                }
                sleep_ms(150);
            }
        } else {
            if (gpio_get(BTN_DOWN) == 0) {
                uint32_t t = time_us_32();
                bool lp = false;
                while (gpio_get(BTN_DOWN) == 0) {
                    if (time_us_32() - t > 1000000) {
                        lp = true;
                        break;
                    }
                    tight_loop_contents();
                }
                if (lp) { 
                    f_close(&c_file); 
                    app_mode = MODE_MENU; 
                    force_full_redraw = true; 
                    draw_menu(); 
                    while (gpio_get(BTN_DOWN) == 0) {
                        tight_loop_contents();
                    }
                }
                else if (!f_eof(&c_file)) { 
                    current_page++;
                    display_page(); 
                }
                sleep_ms(250);
            }
            if (gpio_get(BTN_UP) == 0) {
                uint32_t t = time_us_32();
                bool lp = false;
                while (gpio_get(BTN_UP) == 0) {
                    if (time_us_32() - t > 1000000) { 
                        lp = true;
                        break; 
                    }
                    tight_loop_contents();
                }
                if (lp) { 
                    current_font_size = (current_font_size % 3) + 1; 
                    force_full_redraw = true; 
                    display_page(); 
                    while (gpio_get(BTN_UP) == 0) {
                        tight_loop_contents();
                    }
                }
                else if (current_page > 0) { 
                    current_page--;
                    display_page(); 
                }
                sleep_ms(250);
            }
        }
        sleep_ms(10);
    }
    return 0;
}