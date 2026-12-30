#include "map.h"

#include <algorithm>
#include <cmath>
#include <cstring>

const Theme DAY = {0xCFDEDF, 0xF3EEE1, 0x8FA9AA, 0xDCD4C1, 0x14303A, 0x4C666D, 0xC23B22};
const Theme NIGHT = {0x0B1A21, 0x1A2E37, 0x3F5C66, 0x27404A, 0xE6ECE7, 0x9DB1B3, 0xFF8B5E};

static const int16_t WORLD[] = {
#include "data_world.inc"
};

static double mercY(double lat) {
  lat = std::max(-80.0, std::min(80.0, lat));
  return log(tan(M_PI / 4 + lat * M_PI / 360)) * 180 / M_PI;
}
static uint16_t rgb565(uint32_t c) { return uint16_t(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x1F)); }

static void blend(uint16_t &d, uint32_t c, int a) {  // a: 0..256
  int r = (d >> 11) << 3, g = ((d >> 5) & 63) << 2, b = (d & 31) << 3;
  r += (int((c >> 16) & 255) - r) * a / 256;
  g += (int((c >> 8) & 255) - g) * a / 256;
  b += (int(c & 255) - b) * a / 256;
  d = uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
}

struct Pt { float x, y; };
struct Edge { float x0, y0, x1, y1; };

// Preenche polígonos (regra par-ímpar) com suavização: 4 sublinhas por píxel.
static void fill(uint16_t *px, int w, int h, std::vector<Edge> &e, uint32_t color, int alpha = 256) {
  for (auto &s : e) if (s.y0 > s.y1) std::swap(s.x0, s.x1), std::swap(s.y0, s.y1);
  std::sort(e.begin(), e.end(), [](const Edge &a, const Edge &b) { return a.y0 < b.y0; });
  std::vector<int> act;
  std::vector<float> xs, cov(w + 2);
  size_t next = 0;
  for (int y = 0; y < h; y++) {
    while (next < e.size() && e[next].y0 < y + 1) {
      if (e[next].y1 > y) act.push_back(int(next));
      next++;
    }
    act.erase(std::remove_if(act.begin(), act.end(), [&](int i) { return e[i].y1 <= y; }), act.end());
    if (act.empty()) continue;
    std::fill(cov.begin(), cov.end(), 0.f);
    bool any = false;
    for (int s = 0; s < 4; s++) {
      float yy = y + (s + .5f) / 4;
      xs.clear();
      for (int i : act)
        if (e[i].y0 <= yy && yy < e[i].y1)
          xs.push_back(e[i].x0 + (e[i].x1 - e[i].x0) * (yy - e[i].y0) / (e[i].y1 - e[i].y0));
      std::sort(xs.begin(), xs.end());
      for (size_t i = 0; i + 1 < xs.size(); i += 2) {
        float a = std::max(0.f, xs[i]), b = std::min(float(w), xs[i + 1]);
        if (b <= a) continue;
        any = true;
        int ia = int(a), ib = int(b);
        if (ia == ib) cov[ia] += b - a;
        else {
          cov[ia] += ia + 1 - a;
          for (int x = ia + 1; x < ib; x++) cov[x] += 1;
          cov[ib] += b - ib;
        }
      }
    }
    if (!any) continue;
    uint16_t *row = px + y * w;
    for (int x = 0; x < w; x++)
      if (cov[x] > 0) blend(row[x], color, std::min(alpha, int(cov[x] / 4 * alpha + .5f)));
  }
}

// Segmento grosso com pontas redondas
static void stroke(uint16_t *px, int w, int h, Pt a, Pt b, float width, uint32_t color) {
  float r = width / 2 + .5f, dx = b.x - a.x, dy = b.y - a.y, L = dx * dx + dy * dy;
  if (std::max(a.x, b.x) < -r || std::min(a.x, b.x) > w + r || std::max(a.y, b.y) < -r || std::min(a.y, b.y) > h + r) return;
  int y0 = std::max(0, int(std::min(a.y, b.y) - r)), y1 = std::min(h - 1, int(std::max(a.y, b.y) + r));
  for (int y = y0; y <= y1; y++) {
    // só os x junto ao segmento nesta linha
    float lo = std::min(a.x, b.x), hi = std::max(a.x, b.x);
    if (fabsf(dy) > .01f) {
      float t0 = (y - r - a.y) / dy, t1 = (y + 1 + r - a.y) / dy;
      if (t0 > t1) std::swap(t0, t1);
      t0 = std::max(0.f, std::min(1.f, t0)); t1 = std::max(0.f, std::min(1.f, t1));
      lo = std::min(a.x + dx * t0, a.x + dx * t1); hi = std::max(a.x + dx * t0, a.x + dx * t1);
    }
    int x0 = std::max(0, int(lo - r)), x1 = std::min(w - 1, int(hi + r));
    for (int x = x0; x <= x1; x++) {
      float px_ = x + .5f - a.x, py = y + .5f - a.y, t = L > 0 ? (px_ * dx + py * dy) / L : 0;
      t = std::max(0.f, std::min(1.f, t));
      float d = r - hypotf(px_ - t * dx, py - t * dy);
      if (d > 0) blend(px[y * w + x], color, int(std::min(1.f, d) * 256));
    }
  }
}

void MapView::begin(int w_, int h_, uint16_t *b, uint16_t *o) { w = w_; h = h_; base = b; out = o; key.clear(); }

void MapView::xy(LL p, float &x, float &y) const {
  x = float((p.lon - cx) * k + w / 2.0);
  y = float((cy - mercY(p.lat)) * k + h / 2.0);
}

void MapView::drawBase(const Theme &t) {
  std::fill(base, base + w * h, rgb565(t.sea));
  std::vector<Edge> e;
  std::vector<Pt> pts;
  for (int pass = 0; pass < 2; pass++) {
    for (const int16_t *p = WORLD; *p;) {
      int n = abs(*p), land = *p > 0;
      const int16_t *q = p + 1;
      p = q + 2 * n;
      pts.resize(n);
      float x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
      for (int i = 0; i < n; i++) {
        xy({q[2 * i + 1] / 100.0, q[2 * i] / 100.0}, pts[i].x, pts[i].y);
        x0 = std::min(x0, pts[i].x); x1 = std::max(x1, pts[i].x);
        y0 = std::min(y0, pts[i].y); y1 = std::max(y1, pts[i].y);
      }
      if (x1 < 0 || x0 > w || y1 < 0 || y0 > h) continue;
      if (!pass && land) {
        for (int i = 0; i < n; i++) {
          Pt a = pts[i], b = pts[(i + 1) % n];
          if (a.y != b.y && std::max(a.y, b.y) > 0 && std::min(a.y, b.y) < h) e.push_back({a.x, a.y, b.x, b.y});
        }
      } else if (pass) {
        for (int i = 0; i + 1 < n; i++) stroke(base, w, h, pts[i], pts[i + 1], land ? .9f : .8f, land ? t.coast : t.border);
      }
    }
    if (!pass) fill(base, w, h, e, t.land);
  }
}

// Entre leituras, o avião avança com o rumo e a velocidade conhecidos.
bool MapView::plane(const View &v, ts_t now, LL &at, double &trk) {
  if (!v.hasPos) return false;
  at = {v.pos.lat, v.pos.lon};
  trk = v.pos.track;
  LL d;
  if (v.phase != Phase::Tracking) return true;
  if (v.pos.estimated) {
    if (airportLL(v.flight.dest, d)) trk = atan2((d.lon - at.lon) * cos(at.lat * M_PI / 180), d.lat - at.lat) * 180 / M_PI;
    return true;
  }
  double go = v.pos.gs * 1.852 * std::max<ts_t>(0, std::min<ts_t>(300, now - v.pos.ts)) / 3600;
  at.lat += go / 111.2 * cos(trk * M_PI / 180);
  at.lon += go / 111.2 * sin(trk * M_PI / 180) / cos(at.lat * M_PI / 180);
  return true;
}

void MapView::draw(const View &v, ts_t now, const Theme &t) {
  LL a{36, -14}, b{50, 12}, at{0, 0};
  double trk = 0;
  bool route = v.phase != Phase::Idle && airportLL(v.flight.orig, a) && airportLL(v.flight.dest, b);
  bool pl = route && plane(v, now, at, trk);
  double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
  auto add = [&](LL p) {
    x0 = std::min(x0, p.lon); x1 = std::max(x1, p.lon);
    y0 = std::min(y0, mercY(p.lat)); y1 = std::max(y1, mercY(p.lat));
  };
  for (int i = 0; i <= 4; i++) add(route ? along(a, b, i / 4.0) : i & 1 ? a : b);
  if (pl) add(at);
  char nk[96];
  snprintf(nk, sizeof nk, "%s|%d|%d|%d|%d|%lx", route ? v.flight.key().c_str() : "", int(lround(x0)), int(lround(x1)),
           int(lround(y0)), int(lround(y1)), (unsigned long)t.sea);
  if (key != nk) {
    key = nk;
    double m = std::min(w, h) * .17;
    k = std::min((w - 2 * m) / std::max(4.0, x1 - x0), (h - 2 * m) / std::max(4.0, y1 - y0));
    cx = (x0 + x1) / 2; cy = (y0 + y1) / 2;
    drawBase(t);
  }
  memcpy(out, base, size_t(w) * h * 2);
  if (!route) return;
  Pt p, q;
  if (v.phase != Phase::Landed) {                // o que falta, a tracejado
    LL from = pl ? at : a;
    double len = 0;
    std::vector<Pt> c(61);
    for (int i = 0; i <= 60; i++) { xy(along(from, b, i / 60.0), c[i].x, c[i].y); if (i) len += hypot(c[i].x - c[i - 1].x, c[i].y - c[i - 1].y); }
    double step = 8, pos = 0, nextDot = 0;
    for (int i = 1; i <= 60 && len > 1; i++) {
      double L = hypot(c[i].x - c[i - 1].x, c[i].y - c[i - 1].y);
      for (; nextDot <= pos + L && L > 0; nextDot += step) {
        float f = float((nextDot - pos) / L);
        p = {c[i - 1].x + (c[i].x - c[i - 1].x) * f, c[i - 1].y + (c[i].y - c[i - 1].y) * f};
        stroke(out, w, h, p, p, 2.2f, t.soft);
      }
      pos += L;
    }
  }
  if (pl) {
    for (size_t i = 0; i < v.trail.size(); i++) {
      xy(v.trail[i], p.x, p.y);
      xy(i + 1 < v.trail.size() ? v.trail[i + 1] : at, q.x, q.y);
      stroke(out, w, h, p, q, 3.4f, t.route);
    }
  }
  for (LL z : {a, b}) { xy(z, p.x, p.y); stroke(out, w, h, p, p, 9, t.ink); }
  if (pl && (v.phase != Phase::Landed || v.diverted)) {
    static const float S[][2] = {{0, -13}, {1.2f, -12}, {1.9f, -8}, {1.9f, -3.2f}, {13, 4.2f}, {13, 6.8f}, {1.9f, 3.4f}, {1.9f, 8.6f},
                                 {5, 11}, {5, 13}, {0, 11.6f}, {-5, 13}, {-5, 11}, {-1.9f, 8.6f}, {-1.9f, 3.4f}, {-13, 6.8f},
                                 {-13, 4.2f}, {-1.9f, -3.2f}, {-1.9f, -8}, {-1.2f, -12}};
    const int n = sizeof S / sizeof *S;
    float s = 1.45f, co = cosf(trk * M_PI / 180), si = sinf(trk * M_PI / 180);
    Pt c[n];
    xy(at, p.x, p.y);
    for (int i = 0; i < n; i++) c[i] = {p.x + s * (S[i][0] * co - S[i][1] * si), p.y + s * (S[i][0] * si + S[i][1] * co)};
    std::vector<Edge> e;
    for (int i = 0; i < n; i++) stroke(out, w, h, c[i], c[(i + 1) % n], 3, t.land);
    for (int i = 0; i < n; i++) if (c[i].y != c[(i + 1) % n].y) e.push_back({c[i].x, c[i].y, c[(i + 1) % n].x, c[(i + 1) % n].y});
    fill(out, w, h, e, t.route, v.pos.estimated ? 190 : 256);
  }
}
