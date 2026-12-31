#include "board.h"

#include <Arduino.h>
#include <Wire.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_timer.h>

// Pinos da JC8048W550, iguais em vários projetos públicos para esta placa
static const int BL = 2, SDA_ = 19, SCL_ = 20, TOUCH_RST = 38, BOOT = 0;
static const bool FLIP = false;                   // true: roda 180 graus, se a imagem ficar de pernas para o ar
static esp_lcd_panel_handle_t panel;

// ---- vigia do ecrã ----
// O ecrã lê de dois blocos de 10 linhas, que o driver enche à vez em interrupção. Se ficar um bloco atrasado,
// aparecem restos do texto umas linhas abaixo e a contagem do driver não o nota. Aqui mede-se, em cada imagem,
// o tempo entre o último bloco cheio e o fim do VSYNC: em passo certo são 32 linhas, menos o tempo da cópia, que
// cresce com a PSRAM ocupada. Enquanto passar de 22 o bloco chegou antes de fazer falta; de 22 para baixo, já não.
static const int H_FP = 20, H_PW = 4, H_BP = 40, V_FP = 8, V_PW = 4, V_BP = 8, MHZ = 16;
static const int LINE_NS = (800 + H_FP + H_PW + H_BP) * 1000 / MHZ;            // 54 us
static volatile uint32_t filledAt = 0, slips = 0;
static volatile bool slipped = false;
static IRAM_ATTR bool onFilled(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
  filledAt = uint32_t(esp_timer_get_time()) | 1;
  return false;
}
static IRAM_ATTR bool onVsync(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
  uint32_t t = filledAt;
  if (t) {
    uint32_t dt = uint32_t(esp_timer_get_time()) - t;
    if (dt < uint32_t(22 * LINE_NS / 1000) || dt > uint32_t(45 * LINE_NS / 1000)) slipped = true;
  }
  return false;
}
void boardTick() {
  static uint32_t last = 0;
  if (!slipped || millis() - last < 60) return;    // no máximo de duas em duas imagens
  last = millis();
  slipped = false;
  slips = slips + 1;
  esp_lcd_rgb_panel_restart(panel);                // recomeça entre duas imagens
}
uint32_t boardSlips() { return slips; }

static uint8_t gt = 0;
static int maxX = 800, maxY = 480;               // escala do toque, lida do GT911

void boardLight(int p) {
  p = constrain(p, 0, 100);
  ledcWrite(BL, (p * 4095 + 99) / 100);           // arredonda para cima: 1% não pode dar 0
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
  // O PWM liga e desliga o conversor da luz (U5), e a bobina L1 vibra a essa frequência: a 5 kHz ouvia-se um apito.
  // 150 Hz é o que outro projeto usa nesta placa. Acima do audível, este conversor pode não chegar a arrancar.
  ledcAttach(BL, 150, 12);
  boardLight(0);

  esp_lcd_rgb_panel_config_t c = {};
  c.clk_src = LCD_CLK_SRC_DEFAULT;
  c.timings.pclk_hz = MHZ * 1000000;
  c.timings.h_res = 800;
  c.timings.v_res = 480;
  c.timings.hsync_pulse_width = H_PW;
  c.timings.hsync_back_porch = H_BP;
  c.timings.hsync_front_porch = H_FP;
  c.timings.vsync_pulse_width = V_PW;
  c.timings.vsync_back_porch = V_BP;
  c.timings.vsync_front_porch = V_FP;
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
  esp_lcd_rgb_panel_event_callbacks_t cb = {};
  cb.on_frame_buf_complete = onFilled;
  cb.on_vsync = onVsync;
  if (esp_lcd_new_rgb_panel(&c, &panel) != ESP_OK || esp_lcd_rgb_panel_register_event_callbacks(panel, &cb, nullptr) != ESP_OK) return false;
  if (esp_lcd_panel_reset(panel) != ESP_OK || esp_lcd_panel_init(panel) != ESP_OK) return false;
  if (FLIP) esp_lcd_panel_mirror(panel, true, true);

  pinMode(TOUCH_RST, OUTPUT);
  digitalWrite(TOUCH_RST, LOW);
  delay(20);
  digitalWrite(TOUCH_RST, HIGH);
  delay(250);                                    // o ST7262 pede 250 ms de sinal antes de acender a luz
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
