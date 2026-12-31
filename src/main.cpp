// Moldura de voos: arranque. Os ecrãs estão em ui.cpp, a rede em net.cpp e a lógica em core/.
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <lvgl.h>

#include "board.h"
#include "net.h"
#include "ota.h"
#include "ui.h"

SET_LOOP_TASK_STACK_SIZE(16 * 1024);

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
  boardDraw(a->x1, a->y1, a->x2 + 1, a->y2 + 1, px);
  lv_display_flush_ready(d);
}
static void touch(lv_indev_t *, lv_indev_data_t *d) {
  int x, y;
  d->state = boardTouch(x, y) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  d->point.x = x;
  d->point.y = y;
}
static uint32_t tick() { return millis(); }
static Device *netDevicePtr;

void setup() {
  Serial.begin(115200);
  otaBoot();
  if (!psramFound() || !boardBegin()) {
    Serial.println("Falhou o arranque do ecra ou da PSRAM");
    delay(10000);                                // reiniciar dá ao arranque a hipótese de voltar à versão anterior
    ESP.restart();
  }
  lv_init();
  lv_tick_set_cb(tick);
  lv_display_t *d = lv_display_create(800, 480);
  const size_t n = 800 * 24 * 2;                 // o resto da memória rápida faz falta às ligações seguras
  void *buf = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!buf) buf = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  lv_display_set_buffers(d, buf, nullptr, n, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(d, flush);
  lv_indev_t *in = lv_indev_create();
  lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(in, touch);

  Device &dev = netDevice();
  netDevicePtr = &dev;
  netBegin();
  uiBegin(dev);
}

static void button() {                            // curto: configurar; 10 s: repor de fábrica
  static uint32_t since = 0;
  bool b = boardButton();
  if (b && !since) since = millis() | 1;
  if (b && since && millis() - since > 10000) netDevicePtr->factoryReset();
  if (!b && since) {
    uint32_t t = millis() - since;
    since = 0;
    if (t > 40 && t < 3000) uiButton();
  }
}

void loop() {
  button();
  lv_timer_handler();
  uiTick();
  boardTick();
  uiBeat(lv_display_get_inactive_time(nullptr));
  if (int32_t(millis() - netBeat()) > 600000) restartBecause("rede parada");  // rede encravada há 10 minutos
  if (millis() > 45000) otaConfirm();            // 45 s a trabalhar: a versão nova fica
  delay(5);
}
