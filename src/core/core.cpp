#include "core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// ============================ tempo ============================
static int64_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int yoe = int(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + (yoe * 365 + yoe / 4 - yoe / 100 + doy) - 719468;
}
ts_t utc(int y, int mo, int d, int h, int mi, int s) {
  return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
}
Civil civil(ts_t t) {
  int64_t z = t >= 0 ? t / 86400 : (t - 86399) / 86400;
  int sod = int(t - z * 86400), wd = int(((z + 4) % 7 + 7) % 7);
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int doe = int(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
  const int d = doy - (153 * mp + 2) / 5 + 1, m = mp + (mp < 10 ? 3 : -9);
  return {int(yoe + era * 400) + (m <= 2), m, d, sod / 3600, sod / 60 % 60, sod % 60, wd};
}
static ts_t lastSunday1h(int y, int mo) {
  ts_t t = utc(y, mo, 31, 1);  // março e outubro têm 31 dias
  return t - civil(t).wday * 86400;
}
ts_t lisbonOffset(ts_t t) {
  int y = civil(t).y;
  return t >= lastSunday1h(y, 3) && t < lastSunday1h(y, 10) ? 3600 : 0;
}
std::string hhmm(ts_t t) {
  Civil c = lisbon(t);
  char b[8];
  snprintf(b, sizeof b, "%02d:%02d", c.h & 31, c.mi & 63);
  return b;
}
std::string dayName(ts_t t, ts_t now) {
  static const char *W[] = {"domingo", "segunda", "terça", "quarta", "quinta", "sexta", "sábado"};
  static const char *M[] = {"jan", "fev", "mar", "abr", "mai", "jun", "jul", "ago", "set", "out", "nov", "dez"};
  int64_t a = (t + lisbonOffset(t)) / 86400, b = (now + lisbonOffset(now)) / 86400;
  if (a == b) return "hoje";
  if (a == b + 1) return "amanhã";
  Civil c = lisbon(t);
  return std::string(W[c.wday]) + ", " + std::to_string(c.d) + " " + M[c.mo - 1];
}
ts_t parseIso(const char *s) {
  int y, mo, d, h, mi, se = 0, n = 0;
  if (!s || sscanf(s, "%d-%d-%dT%d:%d%n", &y, &mo, &d, &h, &mi, &n) < 5) return 0;
  s += n;
  if (*s == ':') se = atoi(s + 1), s += 3;
  while (*s && *s != '+' && *s != '-') s++;      // salta fração e Z
  int oh = 0, om = 0;
  char sign = *s;
  if (sign) sscanf(s + 1, "%d:%d", &oh, &om);
  ts_t off = (oh * 3600 + om * 60) * (sign == '-' ? -1 : 1);
  return utc(y, mo, d, h, mi, se) - off;
}

// ========================== geografia ==========================
static const Airport AIRPORTS[] = {
#include "data_airports.inc"
};
const Airport *findAirport(const std::string &i) {
  size_t lo = 0, hi = sizeof AIRPORTS / sizeof *AIRPORTS;
  while (lo < hi) {
    size_t m = (lo + hi) / 2;
    int c = strcmp(AIRPORTS[m].iata, i.c_str());
    if (!c) return &AIRPORTS[m];
    if (c < 0) lo = m + 1; else hi = m;
  }
  return nullptr;
}
std::string cityOf(const std::string &i) {
  auto a = findAirport(i);
  return a ? a->city : i;
}
bool airportLL(const std::string &i, LL &o) {
  auto a = findAirport(i);
  if (a) o = {a->lat100 / 100.0, a->lon100 / 100.0};
  return a;
}
static const double RAD = M_PI / 180;
double km(LL a, LL b) {
  double s1 = sin((b.lat - a.lat) * RAD / 2), s2 = sin((b.lon - a.lon) * RAD / 2);
  return 12742 * asin(std::min(1.0, sqrt(s1 * s1 + cos(a.lat * RAD) * cos(b.lat * RAD) * s2 * s2)));
}
LL along(LL a, LL b, double f) {
  double d = km(a, b) / 6371;
  if (d < 1e-6) return b;
  f = std::max(0.0, std::min(1.0, f));
  double p = sin((1 - f) * d) / sin(d), q = sin(f * d) / sin(d);
  double x = p * cos(a.lat * RAD) * cos(a.lon * RAD) + q * cos(b.lat * RAD) * cos(b.lon * RAD);
  double y = p * cos(a.lat * RAD) * sin(a.lon * RAD) + q * cos(b.lat * RAD) * sin(b.lon * RAD);
  double z = p * sin(a.lat * RAD) + q * sin(b.lat * RAD);
  return {atan2(z, hypot(x, y)) / RAD, atan2(y, x) / RAD};
}

// =========================== escala ============================
std::string Flight::key() const {
  Civil c = civil(std);
  char b[40];
  snprintf(b, sizeof b, "%s|%s%s|%02d%02d", num.c_str(), orig.c_str(), dest.c_str(), c.mo, c.d);
  return b;
}

std::string Duty::name() const { return code.find("SB") != std::string::npos ? "Standby" : "Serviço " + code; }

// Um calendário publicado no iCloud: https://p47-caldav.icloud.com/published/2/...  (não acaba em .ics)
bool appleLink(const std::string &u) {
  size_t s = u.find('/', 8), n = 11;
  return u.compare(0, 8, "https://") == 0 && s != std::string::npos && s > 8 + n && u.compare(s - n, n, ".icloud.com") == 0 &&
         u.compare(s, 11, "/published/") == 0;
}
std::string calendarLink(std::string s) {
  size_t p = s.find("://");
  if (p == std::string::npos || s.size() > 500) return "";
  for (char c : s) if (c <= ' ' || c > '~') return "";
  std::string k = s.substr(0, p);
  for (char &c : k) c = char(tolower(c));
  if (k != "https" && k != "http" && k != "webcal" && k != "webcals") return "";
  s = "https" + s.substr(p);                     // nunca sem cifra
  return appleLink(s) || s.find(".ics") != std::string::npos ? s : "";
}

void IcsParser::feed(const char *p, size_t n) {
  // `cur` guarda a linha até se saber se a seguinte é continuação (começa por espaço)
  for (size_t i = 0; i < n; i++) {
    char c = p[i];
    if (c == '\r') continue;
    if (c == '\n') {
      if (cr) { line(cur); cur.clear(); }
      cr = true;
      continue;
    }
    if (cr) {
      cr = false;
      if (c == ' ' || c == '\t') continue;       // continuação
      line(cur);
      cur.clear();
    }
    if (cur.size() < 4096) cur += c;
  }
}

static std::string unescape(const std::string &v) {
  std::string o;
  for (size_t i = 0; i < v.size(); i++) {
    if (v[i] == '\\' && i + 1 < v.size()) {
      char c = v[++i];
      o += (c == 'n' || c == 'N') ? '\n' : c;
    } else o += v[i];
  }
  return o;
}

void IcsParser::line(const std::string &l) {
  if (l == "BEGIN:VCALENDAR") sawCal = true;
  else if (l == "END:VCALENDAR") sawEnd = true;
  else if (l == "BEGIN:VEVENT") {
    in = true;
    nested = 0;
    cancelled = false;
    for (auto *s : {&desc, &summary, &start, &startP, &end, &endP, &stamp}) s->clear();
  } else if (l == "END:VEVENT") {
    if (in && !cancelled) event();
    in = false;
  } else if (in && l.compare(0, 6, "BEGIN:") == 0) {
    nested++;                                    // os lembretes têm descrição própria, que não interessa
  } else if (in && nested) {
    if (l.compare(0, 4, "END:") == 0) nested--;
  } else if (in) {
    bool q = false;
    size_t k = 0, name = std::string::npos;
    for (; k < l.size(); k++) {                  // ':' fora de aspas separa o valor
      if (l[k] == '"') q = !q;
      else if (!q && l[k] == ';' && name == std::string::npos) name = k;
      else if (!q && l[k] == ':') break;
    }
    if (k >= l.size()) return;
    if (name == std::string::npos) name = k;
    std::string n = l.substr(0, name), par = l.substr(name, k - name), v = l.substr(k + 1);
    if (n == "DESCRIPTION") desc = unescape(v);
    else if (n == "SUMMARY") summary = unescape(v);
    else if (n == "DTSTART") start = v, startP = par;
    else if (n == "DTEND") end = v, endP = par;
    else if (n == "LAST-MODIFIED") stamp = v;
    else if (n == "STATUS") cancelled = v == "CANCELLED";
  }
}

static bool icsTime(const std::string &v, const std::string &par, ts_t &t) {
  int y, mo, d, h = 0, mi = 0, s = 0;
  if (v.size() == 8) {
    if (sscanf(v.c_str(), "%4d%2d%2d", &y, &mo, &d) != 3) return false;
  } else if (sscanf(v.c_str(), "%4d%2d%2dT%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) != 6) return false;
  t = utc(y, mo, d, h, mi, s);
  bool isUtc = !v.empty() && v.back() == 'Z';
  auto in = [&](const char *z) { return par.find(z) != std::string::npos; };
  if (!isUtc && (v.size() == 8 || in("Lisbon") || in("London") || in("Dublin") || in("Madeira") || in("Canary"))) t -= lisbonOffset(t);
  else if (!isUtc && in("Europe/")) t -= lisbonOffset(t) + 3600;
  return true;
}

// Data para uma hora UTC "HHMM", a mais próxima de ref
static ts_t nearest(ts_t ref, int hm) {
  ts_t b = ref - ((ref % 86400) + 86400) % 86400 + (hm / 100) * 3600 + (hm % 100) * 60;
  while (b - ref > 43200) b -= 86400;
  while (ref - b > 43200) b += 86400;
  return b;
}

// "1840", "E1840" (estimada) ou "A1840" (real)
static bool hourMin(const char *s, int &hm) {
  while (*s && (*s < '0' || *s > '9')) s++;
  return sscanf(s, "%4d", &hm) == 1 && hm / 100 < 25 && hm % 100 < 60;
}

// "EJU1234  - AAA  (0615) - BBB  (E1035)"
static bool flightLine(const std::string &d, Flight &f, int &t1, int &t2) {
  for (size_t i = 0; i < d.size(); i++) {
    if (d.compare(i, 3, "EJU") && d.compare(i, 3, "EZY") && d.compare(i, 3, "EZS")) continue;
    char n[8], a[4], b[4], h1[12], h2[12];
    if (sscanf(d.c_str() + i + 3, " %7[0-9A-Z] - %3[A-Z] (%11[^)]) - %3[A-Z] (%11[^)])", n, a, h1, b, h2) == 5 &&
        hourMin(h1, t1) && hourMin(h2, t2) &&
        n[0] >= '0' && n[0] <= '9' && strlen(a) == 3 && strlen(b) == 3 && strcmp(a, b)) {
      f.num = d.substr(i, 3) + n;
      f.orig = a;
      f.dest = b;
      return true;
    }
  }
  return false;
}

void IcsParser::event() {
  if (desc.find("AIMS eCrew app") == std::string::npos) return;
  ts_t s, e;
  if (!icsTime(start, startP, s)) return;
  if (!icsTime(end, endP, e)) e = s;
  r.last = std::max(r.last, start.size() == 8 ? e - 1 : e);
  if (e < since) return;
  Flight f;
  int t1, t2;
  if (flightLine(desc, f, t1, t2)) {
    f.std = nearest(s, t1);
    f.sta = nearest(e, t2);
    if (f.sta <= f.std) f.sta += 86400;
    int hm;
    char h[12];
    size_t p = desc.find("Reporting time");
    if (p != std::string::npos && sscanf(desc.c_str() + p, "Reporting time : %11[0-9A-Z]", h) == 1 && hourMin(h, hm)) f.report = nearest(s, hm);
    p = desc.find("Tail:");
    char reg[12];
    if (p != std::string::npos && sscanf(desc.c_str() + p, "Tail: %11[A-Z0-9-]", reg) == 1) f.reg = reg;
    for (size_t i = 0; i < r.flights.size(); i++)
      if (r.flights[i].key() == f.key()) {       // exportado duas vezes: fica o mais recente
        if (stamp >= stamps[i]) r.flights[i] = f, stamps[i] = stamp;
        return;
      }
    r.flights.push_back(f);
    stamps.push_back(stamp);
  } else {
    char code[12];
    if (sscanf(summary.c_str(), "%11s", code) != 1) return;
    Duty d;
    d.code = code; d.start = s; d.end = e; d.off = start.size() == 8;
    // as horas da descrição são sempre UTC; as do evento dependem do fuso em que o telefone o gravou
    char h1[12], h2[12];
    size_t q = desc.find(d.code + " - ");
    if (!d.off && q != std::string::npos && sscanf(desc.c_str() + q + d.code.size(), " - %*3[A-Z] (%11[^)]) - %*3[A-Z] (%11[^)])", h1, h2) == 2 &&
        hourMin(h1, t1) && hourMin(h2, t2)) {
      d.start = nearest(s, t1);
      d.end = nearest(e, t2);
      if (d.end <= d.start) d.end += 86400;
    }
    for (auto &x : r.duties) if (x.start == d.start && x.code == d.code) return;
    r.duties.push_back(d);
  }
}

bool IcsParser::finish(Roster &out) {
  if (!cur.empty()) line(cur), cur.clear();
  if (!sawCal || !sawEnd) return false;          // download cortado: não apagar a escala boa
  std::sort(r.flights.begin(), r.flights.end(), [](const Flight &a, const Flight &b) { return a.std < b.std; });
  std::sort(r.duties.begin(), r.duties.end(), [](const Duty &a, const Duty &b) { return a.start < b.start; });
  out = r;
  return true;
}

std::string airportAt(LL p) {
  const Airport *best = nullptr;
  double d = 8;                                  // km
  for (auto &a : AIRPORTS) {
    if (fabs(a.lat100 / 100.0 - p.lat) > .1) continue;   // quase todos ficam logo por aqui
    double k = km({a.lat100 / 100.0, a.lon100 / 100.0}, p);
    if (k < d) d = k, best = &a;
  }
  return best ? best->iata : "";
}

// ========================= seguimento ==========================
static const ts_t MIN = 60;

bool Tracker::isDone(const Flight &f) const {
  std::string k = f.key();
  for (auto &d : done) if (d.key == k) return true;
  return false;
}
void Tracker::markDone(const Flight &f, ts_t now) {
  if (!isDone(f)) done.push_back({f.key(), now});
  while (done.size() > 60) done.erase(done.begin());
  dirty = true;
}

bool Tracker::refresh(ts_t now) {
  Roster r;
  if (!sv.calendar(r)) {
    calError = true;
    calNext = now + 2 * MIN;
    return false;
  }
  roster = r;
  calOk = now;
  calError = false;
  calNext = now + cfg.calendarMinutes * MIN;
  if (phase == Phase::Waiting) pick(now);
  return true;
}

// Um voo nunca visto só é dado como perdido 4 h depois da chegada prevista.
void Tracker::pick(ts_t now) {
  hasCur = false;
  for (auto &f : roster.flights)
    if (!isDone(f) && f.sta + 4 * 3600 > now) { cur = f; hasCur = true; return; }
}

void Tracker::tick(ts_t now) {
  if (now >= calNext) refresh(now);
  if (phase == Phase::Waiting) {
    pick(now);
    if (hasCur && cur.report && now >= cur.report && reportedKey != cur.key()) {
      reportedKey = cur.key();                   // à hora de apresentação relê-se a escala, uma vez; se falhar, refresh() marca nova tentativa
      if (calOk < cur.report) refresh(now);
    }
  }
  if (phase == Phase::Landed) afterLanding(now);
  poll(now);
}

void Tracker::offline(ts_t now) {
  if (phase == Phase::Landed) afterLanding(now);
  else if (phase == Phase::Waiting) pick(now);
  else if (hasPos && now - pos.ts > 30 * MIN) noSignal(now);
}

void Tracker::afterLanding(ts_t now) {
  bool soon = false;
  for (auto &f : roster.flights)
    if (!isDone(f) && f.std > cur.std) { soon = now >= f.std - 10 * MIN; break; }
  if (now < landedAt + cfg.afterLandingMinutes * MIN && !soon) return;
  phase = Phase::Waiting;
  hasPos = diverted = assumed = false;
  prev = Pos();
  trail.clear();
  refresh(now);
  pick(now);
}

void Tracker::poll(ts_t now) {
  if (!hasCur || now < pollNext) return;
  bool tracking = phase == Phase::Tracking;
  if (!tracking && !(phase == Phase::Waiting && now >= cur.std - 10 * MIN)) return;
  Civil c = civil(now);
  if (month != c.y * 12 + c.mo) month = c.y * 12 + c.mo, credits = 0, dirty = true;

  bool found = false, seen = now - prev.ts < 6 * MIN;
  Flight f;
  Pos p;
  if (!hasToken || credits < cfg.monthlyCredits) {
    pollN++;
    std::string n = cur.num.substr(3), al = cur.num.substr(0, 3), q = "flights=U2" + n;
    if (al == "EJU") q += ",EC" + n;
    if (al == "EZS") q += ",DS" + n;
    std::string reg = tracking && hasPos && !pos.reg.empty() ? pos.reg : cur.reg;
    // alterna matrícula e número de voo, para apanhar trocas de avião
    if (!reg.empty() && (tracking ? pollN % 4 : pollN % 2)) q = "registrations=" + reg;
    if (!hasToken) q = !reg.empty() && pollN % 5 ? "reg=" + reg : "callsign=" + cur.num;
    // Avião trocado à última hora e indicativo com letras: nem a matrícula nem o número o apanham.
    // Procura-se à volta do aeroporto de partida e confirma-se a rota pelo indicativo.
    LL from;
    bool nearby = !hasToken && !tracking && now >= cur.std + 10 * MIN && pollN % (now > cur.std + 30 * MIN ? 2 : 3) == 0 && airportLL(cur.orig, from);
    if (nearby) {
      char b[48];
      snprintf(b, sizeof b, "point=%.2f/%.2f/120", from.lat, from.lon);
      q = b;
    }
    std::vector<Pos> d;
    int code = sv.live(q, d);
    if (code != 200) {
      apiError = code ? code : -1;
      pollNext = now + (code == 0 || code == 429 || code >= 500 ? 5 : 15) * MIN;
      noSignal(now);
      return;
    }
    apiError = 0;
    if (hasToken && !d.empty()) credits += 8 * int(d.size()), dirty = true;
    found = nearby ? matchNear(d, now, p) : hasToken ? match(d, now, f, p) : matchOpen(d, now, f, p);
    if (nearby) f = cur;
  }
  bool late = !tracking && now > cur.std + 30 * MIN;
  pollNext = now + cfg.pollSeconds * (late ? 2 : 1);
  // primeira vez que se vê o avião no ar: a segunda leitura, que confirma o sentido, vem logo a seguir
  if (!found && !tracking && !seen && prev.alt > 0 && prev.gs > 100 && now - prev.ts < 2 * MIN) pollNext = now + 30;
  if (found) update(f, p, now); else noSignal(now);
}

// Entre os aviões da easyJet que saem do aeroporto, qual faz a rota do nosso voo? Só serve se houver um só.
bool Tracker::matchNear(const std::vector<Pos> &d, ts_t now, Pos &p) {
  LL a;
  if (!airportLL(cur.orig, a)) return false;
  if (askedFor != cur.key()) askedFor = cur.key(), asked.clear(), doubt = false;
  const Pos *best = nullptr;
  int n = 0, lookups = 0;
  for (auto &x : d) {
    std::string al = x.call.substr(0, 3), num = x.call.size() > 3 ? x.call.substr(3) : "";
    if ((al != "EJU" && al != "EZY" && al != "EZS") || num.empty() || num.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos || x.reg.empty() || x.alt <= 0 || x.gs <= 100 || now - x.ts > 120) continue;
    double away = km(a, {x.lat, x.lon}), dir = atan2((x.lon - a.lon) * cos(a.lat * M_PI / 180), x.lat - a.lat) * 180 / M_PI;
    if (away > 25 && fabs(remainder(dir - x.track, 360)) > 90) continue;   // vem a chegar
    if (now - ts_t(away / 9 * 60) < cur.std) continue;                     // a subir faz uns 9 km por minuto: saiu antes da nossa hora
    // número normal, mas de outro voo
    if (num.size() >= 3 && num.find_first_not_of("0123456789") == std::string::npos && num != cur.num.substr(3)) continue;
    int mine = -1;
    for (auto &k : asked) if (k.call == x.call) mine = k.mine;
    if (mine < 0 && lookups < 6) {
      std::string o, t;
      lookups++;
      int r = sv.route(x.call, o, t);
      if (r >= 0) asked.push_back({x.call, (mine = r && o == cur.orig && t == cur.dest) != 0});
    }
    if (mine == 1) n++, best = &x;
  }
  if (n > 1) doubt = true;
  if (n != 1 || doubt) return false;
  p = *best;
  return true;
}

// Sem rota nos dados, o voo reconhece-se pelo sentido: afasta-se da origem e aproxima-se do destino.
bool Tracker::matchOpen(const std::vector<Pos> &d, ts_t now, Flight &f, Pos &p) {
  for (auto &x : d) {
    if (x.reg.empty() || now - x.ts > 300) continue;
    LL at{x.lat, x.lon}, a, b;
    bool air = x.alt > 0 && x.gs > 100;
    if (phase == Phase::Tracking) {
      if (x.reg != pos.reg || !airportLL(cur.dest, b)) continue;
      // reapareceu a afastar-se do destino depois da hora: já aterrou e voltou a sair
      if (air && now - pos.ts > 900 && now > eta() && km(b, at) > km(b, {pos.lat, pos.lon}) + 30) {
        assumed = true;
        land(eta(), now);
        return false;
      }
      f = cur;
      p = x;
      return true;
    }
    Pos q = prev;
    prev = x;
    // estava no chão do aeroporto de partida e já voa: descolou agora, não é preciso outra leitura
    if (air && q.reg == x.reg && q.ts && q.alt <= 0 && x.ts - q.ts < 1800 && airportLL(cur.orig, a) &&
        km(a, {q.lat, q.lon}) < 10 && km(a, at) < 150) { f = cur; p = x; return true; }
    if (!air || q.reg != x.reg || q.alt <= 0 || x.ts - q.ts < 20 || x.ts - q.ts > 900) continue;
    LL was{q.lat, q.lon};
    for (auto &g : roster.flights) {
      if (isDone(g) || g.std < cur.std || g.std > cur.std + 14 * 3600 || g.std - 10 * MIN > now) continue;
      if (!airportLL(g.orig, a) || !airportLL(g.dest, b)) continue;
      double from = km(a, at);
      if (from > 950.0 * (now - g.std + 600) / 3600 + 50) continue;  // longe de mais para ter saído à hora
      if (from - km(a, was) > .5 && (from < 150 || km(b, at) - km(b, was) < -.5)) { f = g; p = x; return true; }
    }
  }
  return false;
}

// Confirma pela rota; antes de descolar aceita também outra perna do mesmo dia.
bool Tracker::match(const std::vector<Pos> &d, ts_t now, Flight &f, Pos &p) const {
  if (phase == Phase::Tracking) {
    for (auto &x : d)
      if ((x.orig == cur.orig && (x.dest == cur.dest || (hasPos && x.reg == pos.reg))) ||
          (hasPos && x.orig.empty() && !x.reg.empty() && x.reg == pos.reg)) { f = cur; p = x; return true; }
    return false;
  }
  for (auto &g : roster.flights) {
    if (isDone(g) || g.std < cur.std || g.std > cur.std + 14 * 3600 || g.std - 90 * MIN > now) continue;
    for (auto &x : d) if (x.orig == g.orig && x.dest == g.dest) { f = g; p = x; return true; }
  }
  return false;
}

void Tracker::update(const Flight &f, const Pos &d, ts_t now) {
  bool airborne = d.alt > 0 && d.gs > 100;
  if (phase == Phase::Waiting) {
    if (!airborne) return;
    for (auto &g : roster.flights) if (g.std < f.std) markDone(g, now);
    Flight nf = f;
    cur = nf;
    phase = Phase::Tracking;
    trail.clear();
    LL o;
    if (airportLL(cur.orig, o) && km(o, {d.lat, d.lon}) < 150) trail.push_back(o);
  }
  pos = d;
  if (!pos.ts) pos.ts = now;
  if (pos.reg.empty()) pos.reg = cur.reg;
  hasPos = true;
  if (trail.size() >= 600) {                     // rasto comprido: fica metade dos pontos
    std::vector<LL> h;
    for (size_t i = 0; i < trail.size(); i += 2) h.push_back(trail[i]);
    trail.swap(h);
  }
  trail.push_back({pos.lat, pos.lon});
  if (pos.alt == 0 && pos.gs < 100) land(now, now);
}

void Tracker::land(ts_t at, ts_t now) {
  LL d;
  phase = Phase::Landed;
  landedAt = at;
  bool onGround = pos.alt == 0 && pos.gs < 100;
  diverted = onGround && airportLL(cur.dest, d) && km(d, {pos.lat, pos.lon}) > 40;
  divertedTo = diverted ? airportAt({pos.lat, pos.lon}) : "";
  markDone(cur, now);
}

// Sem cobertura (oceano) ou avião já desligado no destino.
void Tracker::noSignal(ts_t now) {
  if (phase != Phase::Tracking || !hasPos) return;
  ts_t gap = now - pos.ts;
  LL d;
  bool near = airportLL(cur.dest, d) && km(d, {pos.lat, pos.lon}) < 40 && pos.alt < 6000;
  if (near && gap > 30 * MIN && now > arrival(now) + 15 * MIN) assumed = true, land(arrival(now), now);
  else if (near && gap > 6 * MIN && gap <= 30 * MIN) land(now, now);
  else if (gap > 30 * MIN && now > arrival(now) + 15 * MIN) assumed = true, land(arrival(now), now);
}

ts_t Tracker::eta() const {
  if (hasPos && pos.eta) return pos.eta;
  LL d;
  if (hasPos && airportLL(cur.dest, d) && km(d, {pos.lat, pos.lon}) < 60) return pos.ts + 6 * MIN;
  if (hasPos && pos.gs > 150 && airportLL(cur.dest, d))
    return pos.ts + ts_t(km(d, {pos.lat, pos.lon}) / (pos.gs * 1.852) * 3600) + 8 * MIN;
  return cur.sta;
}

// Há muito sem sinal, não se dá a chegada por feita antes da hora marcada na escala.
ts_t Tracker::arrival(ts_t now) const {
  ts_t e = eta();
  return now - pos.ts > 30 * MIN ? std::max(e, std::min(cur.sta, e + 45 * MIN)) : e;
}

View Tracker::view(ts_t now) const {
  View v;
  for (auto &f : roster.flights) {
    if (isDone(f) || f.sta + 4 * 3600 <= now) continue;
    if (hasCur && phase != Phase::Waiting && f.std <= cur.std) continue;
    if (v.upcoming.size() < 60) v.upcoming.push_back(f);
  }
  for (auto &d : roster.duties) {
    if (d.start <= now && now < d.end) v.duty = d.code;
    if (!d.off && d.end > now && v.duties.size() < 60) v.duties.push_back(d);
  }
  v.calOk = calOk;
  v.last = roster.last;
  v.stale = calError && (!calOk || now - calOk > 6 * 3600);
  if (!hasCur) return v;
  v.flight = cur;
  v.phase = phase;
  if (phase == Phase::Waiting && now >= cur.std - 45 * MIN) v.phase = Phase::Departing;
  if (phase != Phase::Waiting && !v.upcoming.empty()) v.next = v.upcoming[0], v.hasNext = true;
  v.hasPos = hasPos && phase != Phase::Waiting;
  v.pos = pos;
  v.trail = trail;
  v.landedAt = landedAt;
  v.diverted = diverted;
  v.divertedTo = divertedTo;
  v.assumed = assumed;
  if (phase == Phase::Tracking) {
    v.eta = arrival(now);
    ts_t gap = now - pos.ts;
    LL d, here{pos.lat, pos.lon};
    if (gap > 5 * MIN && airportLL(cur.dest, d)) {  // estima a posição na rota direta
      double left = km(here, d), go = std::max(pos.gs, 1) * 1.852 * gap / 3600;
      LL p = along(here, d, std::min(go, std::max(0.0, left - 15)) / std::max(left, 1.0));
      v.pos.lat = p.lat;
      v.pos.lon = p.lon;
      v.pos.estimated = true;
    }
  }
  return v;
}

std::string Tracker::save() const {
  std::string s = std::to_string(month) + " " + std::to_string(credits) + "\n";
  for (auto &d : done) s += d.key + " " + std::to_string((long long)d.at) + "\n";
  return s;
}
void Tracker::load(const std::string &s) {
  size_t p = s.find('\n');
  if (p == std::string::npos) return;
  sscanf(s.c_str(), "%d %d", &month, &credits);
  while (++p < s.size()) {
    size_t e = s.find('\n', p);
    if (e == std::string::npos) break;
    std::string l = s.substr(p, e - p);
    size_t sp = l.find(' ');
    if (sp != std::string::npos) done.push_back({l.substr(0, sp), atoll(l.c_str() + sp + 1)});
    p = e;
  }
}
