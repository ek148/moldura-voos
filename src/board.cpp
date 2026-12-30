#include "board.h"

#include <Arduino.h>
#include <Wire.h>
#include <esp_intr_alloc.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_timer.h>

// Pinos da JC8048W550, iguais em vários projetos públicos para esta placa
static const int BL = 2, SDA_ = 19, SCL_ = 20, TOUCH_RST = 38, BOOT = 0;
static const bool FLIP = false;                   // true: roda 180 graus, se a imagem ficar de pernas para o ar
static esp_lcd_panel_handle_t panel;

// As bibliotecas do Arduino registam as interrupções do ecrã como podendo correr enquanto se grava na flash.
// Não podem: a imagem está na PSRAM, que nesse momento não se lê, e a placa reiniciava (Wi-Fi, definições, Update).
// Sem ESP_INTR_FLAG_IRAM, esperam pelo fim de cada gravação; o driver volta a alinhar a imagem na seguinte.
// O linker troca a função original por esta: -Wl,--wrap=esp_intr_alloc_intrstatus no platformio.ini.
static bool screenIsr = false;
extern "C" esp_err_t __real_esp_intr_alloc_intrstatus(int, int, uint32_t, uint32_t, intr_handler_t, void *, intr_handle_t *);
extern "C" esp_err_t __wrap_esp_intr_alloc_intrstatus(int src, int flags, uint32_t reg, uint32_t mask, intr_handler_t fn, void *arg,
                                                      intr_handle_t *out) {
  if (screenIsr) flags &= ~ESP_INTR_FLAG_IRAM;
  return __real_esp_intr_alloc_intrstatus(src, flags, reg, mask, fn, arg, out);
}

static uint8_t gt = 0;
static int maxX = 800, maxY = 480;               // escala do toque, lida do GT911

void boardLight(int p) {
  p = constrain(p, 0, 100);
  ledcWrite(BL, (p * 255 + 99) / 100);            // arredonda para cima: 1% não pode dar 0
}

static bool rd(uint16_t reg, uint8_t *b, size_t n) {
  Wire.beginTransmission(gt);
  Wire.write(uint8_t(reg >> 8));
  Wire.write(uint8_t(reg));
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(gt, uint8_t(n)) != n) return false;
  for (size_t i = 0; i < n; i++) b[i] = Wire.read();
  return true;
}

bool boardBegin() {
  ledcAttach(BL, 5000, 8);
  boardLight(0);

  esp_lcd_rgb_panel_config_t c = {};
  c.clk_src = LCD_CLK_SRC_DEFAULT;
  c.timings.pclk_hz = 16000000;
  c.timings.h_res = 800;
  c.timings.v_res = 480;
  c.timings.hsync_pulse_width = 4;
  c.timings.hsync_back_porch = 8;
  c.timings.hsync_front_porch = 8;
  c.timings.vsync_pulse_width = 4;
  c.timings.vsync_back_porch = 8;
  c.timings.vsync_front_porch = 8;
  c.timings.flags.pclk_active_neg = 1;
  c.data_width = 16;
  c.bits_per_pixel = 16;
  c.num_fbs = 1;
  c.bounce_buffer_size_px = 800 * 10;            // sem isto a imagem salta quando há desenho ou Wi-Fi
  c.dma_burst_size = 64;
  c.hsync_gpio_num = 39;
  c.vsync_gpio_num = 41;
  c.de_gpio_num = 40;
  c.pclk_gpio_num = 42;
  c.disp_gpio_num = -1;
  const int d[16] = {8, 3, 46, 9, 1, 5, 6, 7, 15, 16, 4, 45, 48, 47, 21, 14};  // B0-4, G0-5, R0-4
  for (int i = 0; i < 16; i++) c.data_gpio_nums[i] = d[i];
  c.flags.fb_in_psram = 1;
  screenIsr = true;
  bool ok = esp_lcd_new_rgb_panel(&c, &panel) == ESP_OK && esp_lcd_panel_reset(panel) == ESP_OK && esp_lcd_panel_init(panel) == ESP_OK;
  screenIsr = false;
  if (!ok) return false;
  if (FLIP) esp_lcd_panel_mirror(panel, true, true);

  // Depois de uma gravação na flash, o driver pode ficar um bloco de 10 linhas atrasado sem dar por isso, e
  // aparecem restos do texto umas linhas abaixo. Recomeçar o envio, entre duas imagens, repõe o passo certo.
  esp_timer_create_args_t a = {};
  a.callback = [](void *) { esp_lcd_rgb_panel_restart(panel); };
  a.name = "alinha";
  esp_timer_handle_t t;
  if (esp_timer_create(&a, &t) == ESP_OK) esp_timer_start_periodic(t, 200000);

  pinMode(TOUCH_RST, OUTPUT);
  digitalWrite(TOUCH_RST, LOW);
  delay(20);
  digitalWrite(TOUCH_RST, HIGH);
  delay(100);
  Wire.begin(SDA_, SCL_, 400000);
  for (uint8_t a : {0x5D, 0x14}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { gt = a; break; }
  }
  pinMode(BOOT, INPUT_PULLUP);
  uint8_t m[4];
  if (gt && rd(0x8048, m, 4)) {
    int mx = m[0] | m[1] << 8, my = m[2] | m[3] << 8;
    if (mx >= 200 && mx <= 4096 && my >= 200 && my <= 4096) maxX = mx, maxY = my;
  }
  Serial.println(gt ? "com toque" : "sem toque: configuracao pelo telemovel");
  return true;
}

bool boardHasTouch() { return gt != 0; }
bool boardButton() { return digitalRead(BOOT) == LOW; }

void boardDraw(int x1, int y1, int x2, int y2, const void *px) { esp_lcd_panel_draw_bitmap(panel, x1, y1, x2, y2, px); }

bool boardTouch(int &x, int &y) {
  static bool down = false;
  static int lx = 0, ly = 0;
  static uint32_t seen = 0;
  uint8_t st, p[4];
  if (gt && rd(0x814E, &st, 1) && (st & 0x80)) {  // há leitura nova
    down = (st & 0x0F) && rd(0x8150, p, 4);
    if (down) {
      lx = constrain((p[0] | p[1] << 8) * 800 / maxX, 0, 799);
      ly = constrain((p[2] | p[3] << 8) * 480 / maxY, 0, 479);
      seen = millis();
    }
    Wire.beginTransmission(gt);
    Wire.write(0x81);
    Wire.write(0x4E);
    Wire.write(0);
    Wire.endTransmission();
  }
  if (down && millis() - seen > 200) down = false;
  x = FLIP ? 799 - lx : lx;
  y = FLIP ? 479 - ly : ly;
  return down;
}
