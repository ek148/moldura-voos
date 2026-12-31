// Núcleo da moldura: escala, seguimento do voo e geografia.
// C++ normal, sem nada do ESP32, para poder ser testado no PC (ver sim/).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using ts_t = int64_t;  // segundos UTC desde 1970

// ---- tempo ----
ts_t utc(int y, int mo, int d, int h = 0, int mi = 0, int s = 0);
struct Civil { int y, mo, d, h, mi, s, wday; };  // wday: 0 = domingo
Civil civil(ts_t t);
ts_t lisbonOffset(ts_t t);                       // 0 ou 3600
inline Civil lisbon(ts_t t) { return civil(t + lisbonOffset(t)); }
std::string hhmm(ts_t t);                        // hora de Lisboa
std::string dayName(ts_t t, ts_t now);           // hoje / amanhã / sexta, 25 dez
ts_t parseIso(const char *s);                    // 0 se inválido

// ---- geografia ----
struct Airport { char iata[4]; int16_t lat100, lon100; const char *city; };
struct LL { double lat, lon; };
const Airport *findAirport(const std::string &iata);
std::string cityOf(const std::string &iata);
bool airportLL(const std::string &iata, LL &out);
std::string airportAt(LL p);                     // código do aeroporto onde se está, ou vazio
double km(LL a, LL b);
LL along(LL a, LL b, double fraction);           // ortodrómica

// ---- escala ----
struct Flight {
  std::string num, orig, dest, reg;
  ts_t std = 0, sta = 0, report = 0;
  std::string key() const;
};
struct Duty {
  std::string code;
  ts_t start = 0, end = 0;
  bool off = false;                              // dia inteiro: folga, férias
  std::string name() const;                      // "Standby" ou "Serviço XYZ"
};
struct Roster {
  std::vector<Flight> flights;
  std::vector<Duty> duties;
  ts_t last = 0;                                 // até onde vai a escala exportada
};

// Arruma o link que a pessoa colou (Google, Apple ou outro). Vazio se não servir.
std::string calendarLink(std::string s);
bool appleLink(const std::string &url);

// Lê o iCal aos bocados, sem o guardar todo em memória. Só aproveita eventos
// do eCrew; os nomes da tripulação e o resto do calendário são ignorados.
class IcsParser {
 public:
  void feed(const char *data, size_t n);
  bool finish(Roster &out);                      // false se não era um calendário completo
  ts_t since = 0;                                // o que acabou antes disto não se guarda
 private:
  void line(const std::string &l);
  void event();
  std::string cur, desc, summary, start, startP, end, endP, stamp;
  std::vector<std::string> stamps;
  int nested = 0;                                // dentro de um lembrete (VALARM)
  bool in = false, cancelled = false, sawCal = false, sawEnd = false, cr = false;
  Roster r;
};

// ---- posição ----
struct Pos {
  double lat = 0, lon = 0;
  int alt = 0, gs = 0, track = 0;
  ts_t ts = 0, eta = 0;
  std::string reg, orig, dest, call;             // call: indicativo, que pode não ser o número do voo (EZY96KV)
  bool estimated = false;
};

struct Services {
  virtual ~Services() {}
  virtual bool calendar(Roster &out) = 0;
  // Devolve o código HTTP (200 = ok, 0 = sem rede). Pedidos: "reg=…" ou "callsign=…" (adsb.lol),
  // "registrations=…" ou "flights=…" (Flightradar24). A adsb.lol não dá rota nem ETA.
  // "point=lat/lon/milhas" (adsb.lol) dá os aviões à volta de um ponto.
  virtual int live(const std::string &query, std::vector<Pos> &out) = 0;
  // Rota de um indicativo (adsbdb.com). 1: encontrada, 0: desconhecida, -1: falhou, voltar a tentar.
  virtual int route(const std::string &, std::string &, std::string &) { return -1; }
};

enum class Phase { Idle, Waiting, Departing, Tracking, Landed };

struct View {
  Phase phase = Phase::Idle;
  Flight flight, next;
  bool hasNext = false, hasPos = false, diverted = false, stale = false;
  bool assumed = false;                          // aterragem presumida, sem sinal
  std::string divertedTo;                        // código do aeroporto para onde divergiu
  Pos pos;
  std::vector<LL> trail;
  ts_t eta = 0, landedAt = 0;
  std::string duty;
  std::vector<Flight> upcoming;
  std::vector<Duty> duties;                      // standbys e outros serviços por acabar, sem folgas
  ts_t calOk = 0, last = 0;
};

struct TrackerConfig {
  int calendarMinutes = 5, pollSeconds = 90, afterLandingMinutes = 30, monthlyCredits = 28000;
};

class Tracker {
 public:
  explicit Tracker(Services &s, TrackerConfig c = TrackerConfig()) : cfg(c), sv(s) {}
  void tick(ts_t now);
  void offline(ts_t now);                        // sem Wi-Fi: segue pela hora prevista, não fica preso no voo
  View view(ts_t now) const;
  void refreshNow() { calNext = 0; }
  void rereadAll() { calNext = pollNext = 0; asked.clear(); }  // botão "Reler tudo"
  // O que tem de sobreviver a um corte de luz: voos feitos e créditos gastos.
  std::string save() const;
  void load(const std::string &s);

  TrackerConfig cfg;
  bool hasToken = true, dirty = false;           // sem token usa a adsb.lol, grátis
  Phase phase = Phase::Waiting;                  // Waiting, Tracking ou Landed
  bool hasCur = false;
  Flight cur;
  Roster roster;
  int credits = 0, apiError = 0;
  bool calError = false;
  ts_t calOk = 0;
  Pos pos;
  bool hasPos = false, diverted = false, assumed = false;
  std::string divertedTo;

 private:
  bool refresh(ts_t now);
  void pick(ts_t now);
  void poll(ts_t now);
  void update(const Flight &f, const Pos &d, ts_t now);
  void noSignal(ts_t now);
  void land(ts_t at, ts_t now);
  bool matchNear(const std::vector<Pos> &d, ts_t now, Pos &p);
  bool matchOpen(const std::vector<Pos> &d, ts_t now, Flight &f, Pos &p);
  void afterLanding(ts_t now);
  bool match(const std::vector<Pos> &d, ts_t now, Flight &f, Pos &p) const;
  ts_t eta() const;
  ts_t arrival(ts_t now) const;
  bool isDone(const Flight &f) const;
  void markDone(const Flight &f, ts_t now);

  Services &sv;
  struct Done { std::string key; ts_t at; };
  std::vector<Done> done;
  struct Asked { std::string call; bool mine; };
  std::vector<Asked> asked;                      // indicativos já consultados para o voo askedFor
  std::string askedFor;
  bool doubt = false;                            // já se viram dois com a mesma rota: não se escolhe nenhum
  std::string reportedKey;
  Pos prev;                                      // leitura anterior, para ver o sentido do voo
  std::vector<LL> trail;
  ts_t landedAt = 0, calNext = 0, pollNext = 0;
  int pollN = 0, month = 0;
};
