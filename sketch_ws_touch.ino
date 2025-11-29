#include <Arduino.h>
#include "Arduino_GFX_Library.h"
#include "Arduino_DriveBus_Library.h"
#include "pin_config.h"
#include <Wire.h>
#include "HWCDC.h"
#include <lvgl.h>
#include "lv_conf.h"
#include "SensorQMI8658.hpp"


#define EXAMPLE_LVGL_TICK_PERIOD_MS 2
#define COLOR_BROWN        lv_color_hex(0x272728)   // deep dark brown
#define COLOR_GRAY         lv_color_hex(0x6E6F70)   // vibrant gray
#define COLOR_GRAY_DARK    lv_color_hex(0x505152)   // darker gray (border & pressed)
#define COLOR_ORANGE       lv_color_hex(0xFF9500)   // vibrant orange
#define COLOR_ORANGE_DARK  lv_color_hex(0xB26901)   // darker orange (border & pressed)
#define COLOR_SHADOW       lv_color_hex(0x4A2C2A)   // deep brown shadow for contrast
#define SYS_EN   41
#define SYS_OUT  40

HWCDC USBSerial;

Arduino_DataBus *bus = new Arduino_ESP32SPI(LCD_DC, LCD_CS, LCD_SCK, LCD_MOSI);

Arduino_GFX *gfx = new Arduino_ST7789(
    bus,
    LCD_RST,     /* RST */
    0,           /* rotation */
    true,        /* IPS */
    LCD_WIDTH,
    LCD_HEIGHT,
    0, 20, 0, 0  /* offsets */
);

std::shared_ptr<Arduino_IIC_DriveBus> IIC_Bus =
  std::make_shared<Arduino_HWIIC>(IIC_SDA, IIC_SCL, &Wire);

void Arduino_IIC_Touch_Interrupt(void);

std::unique_ptr<Arduino_IIC> CST816T(new Arduino_CST816x(
    IIC_Bus,
    CST816T_DEVICE_ADDRESS,
    TP_RST,
    TP_INT,
    Arduino_IIC_Touch_Interrupt));

void Arduino_IIC_Touch_Interrupt() {
  CST816T->IIC_Interrupt_Flag = true;
}

esp_timer_handle_t lvgl_tick_timer = nullptr;

uint32_t screenWidth;
uint32_t screenHeight;

unsigned long lastBatteryUpdateTime = 0;
unsigned long firstBatteryVisibleTime = 0;

bool batteryLabelVisible = false;
const unsigned long batteryFirstDelay = 1000;      // 1 second
const unsigned long batteryUpdateInterval = 60000; // 60 seconds
static lv_obj_t* battery_label;

static lv_disp_draw_buf_t draw_buf;

/* Power management */
bool isPowerOn = true;
unsigned long pressStart = 0;
const unsigned long debounce = 50;

#if LV_USE_LOG != 0
/* Serial debugging */
void my_print(const char *buf) {
  USBSerial.printf(buf);
  USBSerial.flush();
}
#endif

/* Display flushing */
void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
  uint32_t w = (area->x2 - area->x1 + 1);
  uint32_t h = (area->y2 - area->y1 + 1);

#if (LV_COLOR_16_SWAP != 0)
  gfx->draw16bitBeRGBBitmap(area->x1, area->y1, (uint16_t *)&color_p->full, w, h);
#else
  gfx->draw16bitRGBBitmap(area->x1, area->y1, (uint16_t *)&color_p->full, w, h);
#endif

  lv_disp_flush_ready(disp);
}

void example_increase_lvgl_tick(void *arg) {
  /* Tell LVGL how many milliseconds has elapsed */
  lv_tick_inc(EXAMPLE_LVGL_TICK_PERIOD_MS);
}

static uint8_t count = 0;
void example_increase_reboot(void *arg) {
  count++;
  if (count == 30) {
    esp_restart();
  }
}

/* --- LVGL input: touchpad --- */
void my_touchpad_read(lv_indev_drv_t *indev_driver, lv_indev_data_t *data) {
  int32_t touchX = CST816T->IIC_Read_Device_Value(
      CST816T->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_X);
  int32_t touchY = CST816T->IIC_Read_Device_Value(
      CST816T->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_Y);

  if (CST816T->IIC_Interrupt_Flag == true) {
    CST816T->IIC_Interrupt_Flag = false;
    data->state = LV_INDEV_STATE_PR;  // pressed

    if (touchX >= 0 && touchY >= 0) {
      data->point.x = touchX;
      data->point.y = touchY;
      USBSerial.printf("[TOUCH] PR x=%ld, y=%ld\n", touchX, touchY);
    } else {
      USBSerial.println("[TOUCH] PR but invalid coords");
    }
  } else {
    data->state = LV_INDEV_STATE_REL; // released
  }
}

void screen_setup() {
  // Init touch IC
  while (CST816T->begin() == false) {
    USBSerial.println("CST816T initialization fail");
    delay(2000);
  }
  USBSerial.println("CST816T initialization successfully");

  CST816T->IIC_Write_Device_State(
      CST816T->Arduino_IIC_Touch::Device::TOUCH_DEVICE_INTERRUPT_MODE,
      CST816T->Arduino_IIC_Touch::Device_Mode::TOUCH_DEVICE_INTERRUPT_PERIODIC);

  // Init display
  gfx->begin();
  pinMode(LCD_BL, OUTPUT);
  digitalWrite(LCD_BL, HIGH);

  screenWidth = gfx->width();
  screenHeight = gfx->height();

  lv_init();

  lv_color_t *buf1 = (lv_color_t *)heap_caps_malloc(
      screenWidth * screenHeight / 4 * sizeof(lv_color_t),
      MALLOC_CAP_DMA);

  lv_color_t *buf2 = (lv_color_t *)heap_caps_malloc(
      screenWidth * screenHeight / 4 * sizeof(lv_color_t),
      MALLOC_CAP_DMA);

  String LVGL_Arduino = "Hello Arduino! ";
  LVGL_Arduino += String('V') + lv_version_major() + "." + lv_version_minor() + "." + lv_version_patch();
  USBSerial.println(LVGL_Arduino);
  USBSerial.println("I am LVGL_Arduino");

#if LV_USE_LOG != 0
  lv_log_register_print_cb(my_print);
#endif

  lv_disp_draw_buf_init(&draw_buf, buf1, buf2, screenWidth * screenHeight / 4);

  // Display driver
  static lv_disp_drv_t disp_drv;
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = screenWidth;
  disp_drv.ver_res = screenHeight;
  disp_drv.flush_cb = my_disp_flush;
  disp_drv.draw_buf = &draw_buf;
  lv_disp_drv_register(&disp_drv);

  // Input device driver (touch)
  static lv_indev_drv_t indev_drv;
  lv_indev_drv_init(&indev_drv);
  indev_drv.long_press_time = 400; 
  indev_drv.long_press_repeat_time = 100; 
  indev_drv.type = LV_INDEV_TYPE_POINTER;
  indev_drv.read_cb = my_touchpad_read;
  lv_indev_drv_register(&indev_drv);

  // ---------- LVGL tick timer ----------
  const esp_timer_create_args_t lvgl_tick_timer_args = {
    .callback = &example_increase_lvgl_tick,
    .name = "lvgl_tick"
  };

  esp_err_t err = esp_timer_create(&lvgl_tick_timer_args, &lvgl_tick_timer);
  if (err == ESP_OK) {
    esp_timer_start_periodic(lvgl_tick_timer, EXAMPLE_LVGL_TICK_PERIOD_MS * 1000); // microseconds
    USBSerial.println("LVGL tick timer started");
  } else {
    USBSerial.printf("Failed to create LVGL tick timer, err=%d\n", err);
  }
}

/* Battery management */
static void battery_setup() {
  pinMode(SYS_EN, OUTPUT);
  digitalWrite(SYS_EN, HIGH);   // latch power ON
  pinMode(SYS_OUT, INPUT_PULLUP);
}

static void battery_control_loop() {
  if (digitalRead(SYS_OUT) == LOW) {
    if (pressStart == 0) {
      pressStart = millis(); // start of press
    }
  } else {
    // button released
    if (pressStart != 0 && millis() - pressStart > debounce) {
      
      // ---- SHORT PRESS DETECTED ----
      if (isPowerOn) {
        // Turn system OFF
        digitalWrite(SYS_EN, LOW);  // cut system power instantly
      }
      
      // Reset press timestamp
      pressStart = 0;
    }
  }

  /* Battery level*/
  updateBatteryLabel();
}

static void updateBatteryLabel() {
  unsigned long now = millis();

  // --- STEP 1: handle first-time visibility after 1 second ---
  if (!batteryLabelVisible) {
    if (now - firstBatteryVisibleTime >= batteryFirstDelay) {
      batteryLabelVisible = true;
      lv_obj_clear_flag(battery_label, LV_OBJ_FLAG_HIDDEN);
      // Force first update now
      lastBatteryUpdateTime = now - batteryUpdateInterval;  // so the next check passes
    } else {
      return; // Do nothing until time has passed
    }
  }

  // --- STEP 2: update every 60 seconds ---
  if (now - lastBatteryUpdateTime < batteryUpdateInterval) {
    return;
  }
  
  lastBatteryUpdateTime = now;

  // --- STEP 3: read battery voltage and update label ---
  float voltage = readBatteryVoltage();

  // No battery / very low detection
  if (voltage < 2.5f) {
    lv_label_set_text(battery_label, "--%");
    return;
  }

  int pct = batteryPercentFromVoltage(voltage);
  pct = constrain(pct, 0, 100);

  char buf[16];
  snprintf(buf, sizeof(buf), "%d%%", pct);
  lv_label_set_text(battery_label, buf);
}

float readBatteryVoltage() {
  // Configure ADC once; harmless if called repeatedly
  analogReadResolution(12);                       // 0..4095
  analogSetPinAttenuation(BAT_ADC_PIN, ADC_11db); // up to ~3.3V

  int raw = analogRead(BAT_ADC_PIN);

  // Voltage at the ADC pin (after divider)
  float v_pin = (raw / 4095.0f) * 3.3f;

  // Divider is 200k (top) + 100k (bottom) => factor 3
  float v_bat = v_pin * 3.0f;

  // Debug to see what you really get
  USBSerial.print("ADC raw=");
  USBSerial.print(raw);
  USBSerial.print("  v_pin=");
  USBSerial.print(v_pin, 3);
  USBSerial.print("  v_bat=");
  USBSerial.println(v_bat, 3);

  return v_bat;
}

int batteryPercentFromVoltage(float v) {
  if (v >= 4.20f) return 100;
  if (v <= 3.50f) return 0;

  return (int)((v - 3.50f) * (100.0f / (4.20f - 3.50f)));
}

/* --- UI --- */
static lv_style_t style_screen;
static lv_style_t style_btn;
static lv_style_t style_btn_label; 
static lv_style_t style_label_main;
static lv_style_t style_label_minor;
static bool styles_inited = false;

static void init_styles() {
  if (styles_inited) return;
  styles_inited = true;

  /* Screen background */
  lv_style_init(&style_screen);
  lv_style_set_bg_opa(&style_screen, LV_OPA_COVER);
  lv_style_set_bg_color(&style_screen, COLOR_BROWN);

  /* Button style */
  lv_style_init(&style_btn);

  /*  Rounded corners */
  lv_style_set_radius(&style_btn, 30);

  /* Background */
  lv_style_set_bg_opa(&style_btn, LV_OPA_COVER);
  lv_style_set_bg_color(&style_btn, COLOR_ORANGE);      // your orange

  /* Border */
  lv_style_set_border_width(&style_btn, 1);
  lv_style_set_border_color(&style_btn, COLOR_ORANGE_DARK);

  /* Shadow (optimized for large rounded buttons) */
  lv_style_set_shadow_width(&style_btn, 20);            // soft diffusion
  lv_style_set_shadow_color(&style_btn, COLOR_SHADOW);  // deep warm brown
  lv_style_set_shadow_opa(&style_btn, LV_OPA_70);       // stronger visibility
  lv_style_set_shadow_spread(&style_btn, 2);            // visible lift
  lv_style_set_shadow_ofs_x(&style_btn, 0);             // centered
  lv_style_set_shadow_ofs_y(&style_btn, 6);             // subtle drop shadow

  /* Button label style */
  lv_style_init(&style_btn_label);
  lv_style_set_text_font(&style_btn_label, &lv_font_montserrat_18);
  lv_style_set_text_color(&style_btn_label, lv_color_white());      // nice contrast
  //lv_style_set_text_letter_space(&style_btn_label, 1);              // tiny “heavier” feel

  /* Padding (improves touchability) */
  lv_style_set_pad_hor(&style_btn, 20);
  lv_style_set_pad_ver(&style_btn, 14);

  /* Main label style*/
  lv_style_init(&style_label_main);
  lv_style_set_text_font(&style_label_main, &lv_font_montserrat_22); // font size
  lv_style_set_text_color(&style_label_main, lv_color_hex(0xFFFFFF)); // white color
  
  /* Minor label style*/
  lv_style_init(&style_label_minor);
  lv_style_set_text_font(&style_label_minor, &lv_font_montserrat_14); // font size
  lv_style_set_text_color(&style_label_minor, lv_color_hex(0xFFFFFF)); // white color
}

lv_obj_t *screen1;
lv_obj_t *screen2;
static uint8_t current_screen = 0; // 0 = screen1, 1 = screen2

static void btn_next_event_cb(lv_event_t *e);
static void btn_prev_event_cb(lv_event_t *e);
static void switch_to_screen(uint8_t index);

static lv_obj_t * create_logo(lv_obj_t * parent)
{
  const lv_coord_t logo_diam = 70;   // circle diameter
  const lv_coord_t y_offset  = 20;   // distance from top edge

  /* Red circle */
  lv_obj_t *circle = lv_obj_create(parent);
  lv_obj_set_size(circle, logo_diam, logo_diam);
  lv_obj_align(circle, LV_ALIGN_TOP_MID, 0, y_offset);

  lv_obj_clear_flag(circle, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(circle, lv_color_hex(0xF05264), 0);   // red
  lv_obj_set_style_border_width(circle, 0, 0);
  
  /* White pixel squares */
  const lv_coord_t px_size = 8;   // square size
  const lv_coord_t gap_h   = 8;   // horizontal gap
  const lv_coord_t gap_v   = 2;   // vertical gap
  const int rows = 4;

  // Total height of 4 rows
  const lv_coord_t total_h = rows * px_size + (rows - 1) * gap_v;
  const lv_coord_t start_y = (logo_diam - total_h) / 2;

  // Helper to create one pixel
  auto create_sq = [&](lv_coord_t x, lv_coord_t y)
  {
      lv_obj_t *sq = lv_obj_create(circle);
      lv_obj_clear_flag(sq, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_set_size(sq, px_size, px_size);

      lv_obj_set_style_bg_color(sq, lv_color_white(), 0);
      lv_obj_set_style_radius(sq, 2, 0);
      lv_obj_set_style_border_width(sq, 0, 0);

      lv_obj_set_pos(sq, x, y);
  };

  /*  Row 1: 3 squares (the wide row) */
  const int cols_r1 = 3;
  const int x_coeff = 12;
  const int y_coeff = 12;
  const lv_coord_t row1_w = cols_r1 * px_size + (cols_r1 - 1) * gap_h;
  const lv_coord_t row1_x0 = (logo_diam - row1_w) / 2 - x_coeff;
  const lv_coord_t row1_y  = start_y + 1 * (px_size + gap_v) - y_coeff;

  lv_coord_t r1_x0 = row1_x0 + 0 * (px_size + gap_h);
  lv_coord_t r1_x1 = row1_x0 + 1 * (px_size + gap_h);
  lv_coord_t r1_x2 = row1_x0 + 2 * (px_size + gap_h);

  create_sq(r1_x0, row1_y);
  create_sq(r1_x1, row1_y);
  create_sq(r1_x2, row1_y);

  /* Row 0: 2 squares above the gaps */
  const lv_coord_t row0_y = start_y + 0 * (px_size + gap_v) - y_coeff;

  // gap centers
  lv_coord_t gap0_center = r1_x0 + px_size + gap_h / 2;
  lv_coord_t gap1_center = r1_x1 + px_size + gap_h / 2;

  lv_coord_t r0_x0 = gap0_center - px_size / 2;
  lv_coord_t r0_x1 = gap1_center - px_size / 2;

  create_sq(r0_x0, row0_y);
  create_sq(r0_x1, row0_y);

  /* Row 2: 2 squares aligned with Row 0 */
  lv_coord_t row2_y = start_y + 2 * (px_size + gap_v) - y_coeff;
  create_sq(r0_x0, row2_y);
  create_sq(r0_x1, row2_y);

  /* Row 3: 1 centered square */
  lv_coord_t row3_y = start_y + 3 * (px_size + gap_v) - y_coeff;

  lv_coord_t r3_x = r1_x1; // center square of row 1
  create_sq(r3_x, row3_y);

  return circle;
}

static void create_battery_label(lv_obj_t *parent) {
  battery_label = lv_label_create(parent);          // ← create it here
  lv_label_set_text(battery_label, "");
  lv_obj_add_style(battery_label, &style_label_minor, LV_PART_MAIN);
  lv_obj_align(battery_label, LV_ALIGN_TOP_RIGHT, -20, 10);
  lv_obj_add_flag(battery_label, LV_OBJ_FLAG_HIDDEN);

  firstBatteryVisibleTime = millis();
}

static void create_screen1() {
  init_styles();
  screen1 = lv_obj_create(NULL);
  lv_obj_add_style(screen1, &style_screen, LV_PART_MAIN);
  lv_obj_clear_flag(screen1, LV_OBJ_FLAG_SCROLLABLE);

  /* Logo */
  lv_obj_t *logo = create_logo(screen1);  

  /* Labels for Screen 1 */
  // Title label
  lv_obj_t *lbl = lv_label_create(screen1);
  lv_label_set_text(lbl, "EKG Patch\nSimulator");
  lv_obj_add_style(lbl, &style_label_main, LV_PART_MAIN);
  lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 100); // a bit under the logo

  lv_obj_t *lbl_v = lv_label_create(screen1);
  lv_label_set_text(lbl_v, "v1.0");
  lv_obj_add_style(lbl_v, &style_label_minor, LV_PART_MAIN);
  lv_obj_align(lbl_v, LV_ALIGN_TOP_MID, 0, 150); // a bit under the lbl

  /* Battery label */
  create_battery_label(screen1);

  /* Next button (go to screen 2) */
  lv_obj_t *btn_next = lv_btn_create(screen1);
  lv_obj_add_style(btn_next, &style_btn, LV_PART_MAIN);
  lv_obj_set_size(btn_next, 90, 60);
  lv_obj_align(btn_next, LV_ALIGN_BOTTOM_RIGHT, -15, -20);
  lv_obj_add_event_cb(btn_next, btn_next_event_cb, LV_EVENT_ALL, NULL);

  lv_obj_t *lbl_next = lv_label_create(btn_next);
  lv_label_set_text(lbl_next, "NEXT");
  lv_obj_add_style(lbl_next, &style_btn_label, LV_PART_MAIN);
  lv_obj_center(lbl_next);

  /* Prev button (wrap to screen 2 for now) */
  lv_obj_t *btn_prev = lv_btn_create(screen1);
  lv_obj_add_style(btn_prev, &style_btn, LV_PART_MAIN);
  lv_obj_set_size(btn_prev, 90, 60);
  lv_obj_align(btn_prev, LV_ALIGN_BOTTOM_LEFT, 15, -20);
  lv_obj_add_event_cb(btn_prev, btn_prev_event_cb, LV_EVENT_ALL, NULL);

  lv_obj_t *lbl_prev = lv_label_create(btn_prev);
  lv_label_set_text(lbl_prev, "PREV");
  lv_obj_add_style(lbl_prev, &style_btn_label, LV_PART_MAIN);
  lv_obj_center(lbl_prev);
}

static void create_screen2() {
  screen2 = lv_obj_create(NULL);
  lv_obj_add_style(screen2, &style_screen, LV_PART_MAIN);
  lv_obj_clear_flag(screen2, LV_OBJ_FLAG_SCROLLABLE);

  // Label for Screen 2
  lv_obj_t *lbl = lv_label_create(screen2);
  lv_label_set_text(lbl, "Screen 2");
  lv_obj_align(lbl, LV_ALIGN_CENTER, 0, -40);

  // Next button (wrap back to screen 1)
  lv_obj_t *btn_next = lv_btn_create(screen2);
  lv_obj_add_style(btn_next, &style_btn, LV_PART_MAIN);
  lv_obj_set_size(btn_next, 90, 60);
  lv_obj_align(btn_next, LV_ALIGN_BOTTOM_RIGHT, -15, -20);
  lv_obj_add_event_cb(btn_next, btn_next_event_cb, LV_EVENT_ALL, NULL);

  lv_obj_t *lbl_next = lv_label_create(btn_next);
  lv_label_set_text(lbl_next, "NEXT");
  lv_obj_add_style(lbl_next, &style_btn_label, LV_PART_MAIN);
  lv_obj_center(lbl_next);

  // Prev button
  lv_obj_t *btn_prev = lv_btn_create(screen2);
  lv_obj_add_style(btn_prev, &style_btn, LV_PART_MAIN);
  lv_obj_set_size(btn_prev, 90, 60);
  lv_obj_align(btn_prev, LV_ALIGN_BOTTOM_LEFT, 15, -20);
  lv_obj_add_event_cb(btn_prev, btn_prev_event_cb, LV_EVENT_ALL, NULL);

  lv_obj_t *lbl_prev = lv_label_create(btn_prev);
  lv_label_set_text(lbl_prev, "PREV");
  lv_obj_add_style(lbl_prev, &style_btn_label, LV_PART_MAIN);
  lv_obj_center(lbl_prev);
}

// Central function to change screens
static void switch_to_screen(uint8_t index) {
  current_screen = index;

  if (index == 0) {
    lv_scr_load(screen1);
  } else if (index == 1) {
    lv_scr_load(screen2);
  }
}

// Button callbacks
static void btn_next_event_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

  USBSerial.println("Next button CLICKED");
  // Toggle 0 ↔ 1 for now (two screens)
  uint8_t next = (current_screen + 1) % 2;
  switch_to_screen(next);
}

static void btn_prev_event_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

  USBSerial.println("Prev button CLICKED");
  // Toggle 1 ↔ 0
  uint8_t prev = (current_screen + 1) % 2; // same as next in 2-screen system
  switch_to_screen(prev);
}

void setup() {
  USBSerial.begin(115200); /* prepare for possible serial debug */

  // pinMode(LCD_EN, OUTPUT);
  // digitalWrite(LCD_EN, HIGH);

  /* Battery setup */
  battery_setup();

  /* Screen setup */
  screen_setup();

  /* UI */
  create_screen1();
  create_screen2();
  switch_to_screen(0);  // show Screen 1 on boot

  USBSerial.println("Setup done");
}

void loop() {
  lv_timer_handler(); /* let the GUI do its work */
  battery_control_loop();
  delay(5);
}
