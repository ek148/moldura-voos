// Desenha o mapa (terra, costa, fronteiras, rota e avião) numa imagem RGB565.
#pragma once
#include "core.h"

struct Theme { uint32_t sea, land, coast, border, ink, soft, route; };
extern const Theme DAY, NIGHT;

class MapView {
 public:
  // base e out: w*h píxeis cada. O fundo só é redesenhado quando o enquadramento muda.
  void begin(int w, int h, uint16_t *base, uint16_t *out);
  void draw(const View &v, ts_t now, const Theme &t);
  void xy(LL p, float &x, float &y) const;
  static bool plane(const View &v, ts_t now, LL &at, double &track);
 private:
  void drawBase(const Theme &t);
  int w = 0, h = 0;
  uint16_t *base = nullptr, *out = nullptr;
  double cx = 0, cy = 0, k = 1;
  std::string key;
};
