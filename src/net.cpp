#include "core/night.h"
#include "net.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_random.h>
#include <esp_system.h>

#include <atomic>
#include <functional>

#include "board.h"
#include "ota.h"
#include "version.h"
#if __has_include("repo.h")
#include "repo.h"                                // UPDATE_REPO "conta/projeto": de onde vêm as versões novas
#endif

static SemaphoreHandle_t mx;
struct Lock {
  Lock() { xSemaphoreTake(mx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mx); }
};
static Preferences prefs;
// As duas tarefas vigiam-se uma à outra: se uma encravar, a outra reinicia a moldura.
static std::atomic<uint32_t> beatNet, beatUi, idleUi;
uint32_t netBeat() { return beatNet; }
void restartBecause(const char *why) {
  prefs.putString("motivo", why);
  prefs.putBool("calada", true);
  delay(50);
  ESP.restart();
}
static std::string whyBoot;                      // motivo guardado no arranque anterior
void uiBeat(uint32_t idleMs) { beatUi = millis(); idleUi = idleMs; }

static ts_t clockNow() {
  time_t t = time(nullptr);
  return t > 1700000000 ? ts_t(t) : 0;           // 0: ainda sem hora da internet
}

// ---------- HTTPS ----------
static std::string netWhy;                       // porque falhou o último pedido (só a tarefa de rede lhe mexe)
// Entrega o corpo aos bocados. Devolve o código HTTP, ou 0 se a rede falhar ou o download ficar a meio.
static int getOnce(const std::string &url, const std::string &token, const std::function<void(const char *, int)> &sink, int64_t *size, std::string &location) {
  esp_http_client_config_t c = {};
  c.url = url.c_str();
  c.timeout_ms = 15000;
  c.buffer_size = 4096;
  c.buffer_size_tx = 4096;
  c.user_data = &location;
  c.event_handler = [](esp_http_client_event_t *e) -> esp_err_t {
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "Location")) *(std::string *)e->user_data = e->header_value;
    return ESP_OK;
  };
  c.crt_bundle_attach = esp_crt_bundle_attach;   // confirma o certificado do servidor
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (!h) return 0;
  // o iCloud responde 400 a quem não se apresente como um browser
  esp_http_client_set_header(h, "User-Agent", appleLink(url) ? "Mozilla/5.0" : "moldura-voos/" FW_VERSION);
  if (!token.empty()) {
    esp_http_client_set_header(h, "Accept", "application/json");
    esp_http_client_set_header(h, "Accept-Version", "v1");
    esp_http_client_set_header(h, "Authorization", ("Bearer " + token).c_str());
  }
  int code = 0;
  int64_t len = -1;
  netWhy.clear();
  esp_err_t err = esp_http_client_open(h, 0);
  if (err != ESP_OK) netWhy = std::string("ligar, ") + esp_err_to_name(err);
  else if ((len = esp_http_client_fetch_headers(h)) < 0) netWhy = "sem resposta";
  else {
    code = esp_http_client_get_status_code(h);
    if (size) *size = len;
    char buf[1024];
    int n;
    // de um reencaminhamento só interessa o endereço novo
    while ((n = code / 100 == 3 ? 0 : esp_http_client_read(h, buf, sizeof buf)) > 0) {
      beatNet = millis();
      if (code == 200) sink(buf, n);
    }
    if (n < 0 || (code == 200 && !esp_http_client_is_complete_data_received(h))) code = 0, netWhy = "cortado a meio";
  }
  esp_http_client_close(h);
  esp_http_client_cleanup(h);
  return code;
}

// O GitHub entrega os ficheiros noutro endereço. Cada salto usa uma ligação nova: a biblioteca não limpa
// o estado da resposta anterior e daria o ficheiro por acabado sem o ler.
static int get(std::string url, const std::string &token, const std::function<void(const char *, int)> &sink, int64_t *size = nullptr) {
  for (int i = 0; i < 6; i++) {
    std::string next;
    int code = getOnce(url, token, sink, size, next);
    if (code / 100 != 3 || !token.empty()) return code;
    if (next.compare(0, 8, "https://")) return 0;
    url = next;
  }
  return 0;
}

// ---------- serviços para o núcleo ----------
static Settings active;                          // cópia usada pela tarefa de rede (com mx)
static std::string activeIcal() { Lock l; return active.ical; }
static std::string activeToken() { Lock l; return active.token; }

struct Online : Services {
  int lastCal = 0;
  bool slowCal = false;
  bool calendar(Roster &out) override {
    std::string u = activeIcal();
    if (u.empty()) return false;
    IcsParser p;
    if (clockNow()) p.since = clockNow() - 3 * 86400;
    uint32_t t = millis();
    lastCal = get(u, "", [&](const char *d, int n) { p.feed(d, n); });
    slowCal = millis() - t > 8000;
    return lastCal == 200 && p.finish(out);
  }
  // adsb.lol: rede comunitária, grátis e sem chave, licença ODbL. Limite: 500 pedidos por dia.
  int open(const std::string &q, std::vector<Pos> &out) {
    std::string body, u = "https://api.adsb.lol/v2/" + q;
    size_t eq = u.find('=');
    if (eq != std::string::npos) u[eq] = '/';
    int code = get(u, "", [&](const char *d, int n) { if (body.size() < 600000) body.append(d, n); });
    if (code == 404) return 200;                 // avião sem sinal
    if (code != 200) return code;
    JsonDocument j, want;                        // à volta de um aeroporto são centenas: só o que interessa
    for (const char *k : {"lat", "lon", "alt_baro", "alt_geom", "gs", "track", "seen_pos", "r", "flight"}) want["ac"][0][k] = true;
    if (deserializeJson(j, body, DeserializationOption::Filter(want))) return 0;
    ts_t now = clockNow();
    for (JsonObject o : j["ac"].as<JsonArray>()) {
      if (!o["lat"].is<double>() || !o["lon"].is<double>()) continue;
      Pos p;
      p.lat = o["lat"];
      p.lon = o["lon"];
      p.alt = o["alt_baro"].is<int>() ? std::max(1, o["alt_baro"].as<int>()) : 0;  // no chão vem "ground"
      if (!o["alt_baro"].is<int>() && !o["alt_baro"].is<const char *>()) p.alt = std::max(1, o["alt_geom"] | 1);
      p.gs = int(o["gs"] | 0.0);
      p.track = int(o["track"] | 0.0);
      p.ts = now - ts_t(o["seen_pos"] | 0.0);
      p.reg = o["r"] | "";
      p.call = o["flight"] | "";
      while (!p.call.empty() && p.call.back() == ' ') p.call.pop_back();
      out.push_back(p);
    }
    return 200;
  }
  int route(const std::string &call, std::string &orig, std::string &dest) override;
  int live(const std::string &q, std::vector<Pos> &out) override {
    if (q.rfind("reg=", 0) == 0 || q.rfind("callsign=", 0) == 0 || q.rfind("point=", 0) == 0) return open(q, out);
    std::string body;
    int code = get("https://fr24api.flightradar24.com/api/live/flight-positions/full?limit=5&" + q, activeToken(),
                   [&](const char *d, int n) { if (body.size() < 16384) body.append(d, n); });
    if (code != 200) return code;
    JsonDocument j;
    if (deserializeJson(j, body)) return 0;
    for (JsonObject o : j["data"].as<JsonArray>()) {
      Pos p;
      p.lat = o["lat"] | 0.0;
      p.lon = o["lon"] | 0.0;
      p.alt = o["alt"] | 0;
      p.gs = o["gspeed"] | 0;
      p.track = o["track"] | 0;
      p.ts = parseIso(o["timestamp"] | "");
      p.eta = parseIso(o["eta"] | "");
      p.reg = o["reg"] | "";
      p.orig = o["orig_iata"] | "";
      p.dest = o["dest_iata"] | "";
      out.push_back(p);
    }
    return 200;
  }
};
int Online::route(const std::string &call, std::string &orig, std::string &dest) {
  std::string body;
  int code = get("https://api.adsbdb.com/v0/callsign/" + call, "", [&](const char *d, int n) { if (body.size() < 8192) body.append(d, n); });
  if (code == 404) return 0;
  JsonDocument j;
  if (code != 200 || deserializeJson(j, body)) return -1;
  JsonObject r = j["response"]["flightroute"];
  orig = r["origin"]["iata_code"] | "";
  dest = r["destination"]["iata_code"] | "";
  return !orig.empty() && !dest.empty();
}
static Online online;
static Tracker tracker(online);

// ---------- estado partilhado ----------
static View shown;                               // com mx
static TestResult tests;                         // com mx
static std::string info;                         // com mx
static std::vector<WifiNet> nets;                // com mx
static std::string joinSsid, joinPass;           // com mx
static std::string gotIcal, gotToken, gotName, gotSsid, gotPass;  // com mx
static int gotBright, gotRest;             // com mx
static std::atomic<bool> wantScan, scanDone, wantJoin, joining, wantTest, wantRefresh, wantAll, portalOn, portalNew, hotOn, wantHot;
static std::atomic<int> joinState, liveState, updPct{-1};
static std::atomic<bool> updOn, wantFetch;
static std::string updError;                     // com mx
static std::atomic<uint32_t> portalKey;

static void doScan() {
  int n = -1;
  for (int i = 0; i < 3 && n < 0; i++) {         // a tentar ligar a uma rede que não existe, a procura falha
    if (WiFi.status() != WL_CONNECTED) WiFi.disconnect(), delay(200);
    n = WiFi.scanNetworks();
  }
  std::vector<WifiNet> v;
  for (int i = 0; i < n; i++) {                  // já vêm da mais forte para a mais fraca
    std::string s = WiFi.SSID(i).c_str();
    bool dup = s.empty();
    for (auto &x : v) dup |= x.ssid == s;
    int r = WiFi.RSSI(i);
    if (!dup && v.size() < 20) v.push_back({s, r > -60 ? 4 : r > -70 ? 3 : r > -80 ? 2 : 1, WiFi.encryptionType(i) == WIFI_AUTH_OPEN});
  }
  WiFi.scanDelete();
  { Lock l; nets = v; }
  scanDone = true;
}

// ---------- página do telemóvel ----------
static WebServer web(80);
static DNSServer dns;
static char hotSsid[20], hotPass[12];
static int badKeys;

static const char PAGE[] PROGMEM = R"(<!DOCTYPE html><html lang="pt-PT"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Moldura de voos</title><style>
body{font:17px/1.5 system-ui,sans-serif;margin:0;background:#cfdedf;color:#14303a}main{max-width:32em;margin:auto;padding:24px 20px 48px}
h1{font-size:28px;line-height:1.2;margin:0 0 20px}label{display:block;font-weight:600;margin-top:24px}
p{margin:2px 0 8px;color:#38535b;font-size:15px}input,select{width:100%;box-sizing:border-box;font:16px system-ui;padding:14px;border:1px solid #6f8b8d;border-radius:8px;background:#fff;color:inherit}
details{margin-top:24px}button{width:100%;margin-top:32px;padding:16px;font:600 18px system-ui;border:0;border-radius:8px;background:#b5361d;color:#fff}</style><main>)";

static bool viaHot() { return hotOn && web.client().localIP() == WiFi.softAPIP(); }
static bool authed() {
  if (viaHot()) return true;                     // quem entrou na rede da moldura já leu a password no ecrã
  if (portalOn && web.arg("k") == String(portalKey.load())) return true;
  if (++badKeys >= 10) portalOn = false;         // acabou-se: é preciso voltar a abrir no ecrã
  return false;
}
static bool keyOk() {
  if (authed()) return true;
  web.send(403, "text/plain; charset=utf-8", "Código errado ou expirado. Aponta outra vez a câmara ao ecrã da moldura.");
  return false;
}
static void page(const String &b, int code = 200) {
  web.sendHeader("Cache-Control", "no-store");
  web.send(code, "text/html; charset=utf-8", String(FPSTR(PAGE)) + b + "</main></html>");
}
static String esc(const std::string &s) {
  String o;
  for (char c : s) {
    if (c == '<') o += "&lt;"; else if (c == '&') o += "&amp;"; else if (c == '"') o += "&quot;"; else o += c;
  }
  return o;
}
static void formPage(const char *err) {
  int bright, rest;
  { Lock l; bright = active.bright; rest = active.rest; }
  String b = "<h1>Moldura de voos</h1>";
  if (err) b += "<p style='color:#b5361d;font-weight:600'>" + String(err) + "</p>";
  b += "<form method=post action=/guardar><input type=hidden name=k value=" + String(portalKey.load()) + ">"
       ;
  if (viaHot()) {
    b += "<label for=s>Wi-Fi de casa</label><p>Só aparecem redes de 2,4 GHz.</p><select id=s name=ssid><option value=''>Escolhe a rede</option>";
    Lock l;
    for (auto &x : nets) b += "<option>" + esc(x.ssid) + "</option>";
    b += "</select><label for=w>Password do Wi-Fi</label><input id=w name=pass type=password maxlength=63 autocomplete=off>";
  }
  b += "<label for=i>Link do calendário</label><p><b>Google</b>, no PC: Definições, o calendário da escala, "
       "Integrar calendário, <b>Endereço secreto em formato iCal</b>.</p>"
       "<p><b>Apple</b>, no iPhone: app Calendário, Calendários, o <b>i</b> ao lado do calendário da escala (tem de ser do iCloud), "
       "liga <b>Calendário público</b> e copia o link. Só quem tiver o link o vê.</p>"
       "<input id=i name=ical type=url autocomplete=off placeholder='https://… ou webcal://…'>"
       "<label for=n>Nome a mostrar</label><p>Aparece como «… vai a caminho de Lisboa».</p>"
       "<input id=n name=name maxlength=16 autocomplete=off>"
;
  if (viaHot()) {
    b += "<label for=l>Brilho aceso</label><p>Durante 1 minuto, quando o avião descola ou aterra.</p>"
         "<input id=l name=luz type=range min=30 max=100 value=" + String(bright) + ">"
         "<label for=r>Brilho em repouso</label><p>O resto do tempo. O ecrã nunca apaga.</p>"
         "<input id=r name=repouso type=range min=1 max=30 value=" + String(rest) + ">";
  }
  b += "<details><summary>Opcional: Flightradar24</summary><p>Sem token, a moldura usa a adsb.lol, que é grátis. "
       "Com um token teu da API paga do Flightradar24, há melhor cobertura.</p><input name=token type=password autocomplete=off></details>"
       "<p style='margin-top:20px'>O que deixares em branco fica como estava.</p><button>Guardar na moldura</button></form>";
  if (viaHot()) b += "<p style='margin-top:32px'><a href=/update>Atualizar o programa da moldura</a></p>";
  b += "<p style='margin-top:32px'>Posições dos aviões: adsb.lol, licença ODbL 1.0. Rotas: adsbdb.com.</p>";
  page(b, err ? 400 : 200);
}
static std::string clean(String s) { s.trim(); return s.c_str(); }
static void savePage() {
  if (!keyOk()) return;
  std::string i = clean(web.arg("ical")), t = clean(web.arg("token")), n = clean(web.arg("name"));
  if (!i.empty() && (i = calendarLink(i)).empty())
    return formPage("Esse link não é o de um calendário. No Google acaba em .ics; na Apple começa por webcal:// e tem icloud.com/published.");
  if (i.empty() && activeIcal().empty()) return formPage("Falta o link do calendário.");
  for (char c : t) if (c <= ' ' || c > '~') return formPage("O token tem espaços ou letras a mais. Copia-o outra vez.");
  if (t.size() > 800) return formPage("O token é comprido de mais. Copia-o outra vez.");
  bool hot = viaHot();
  std::string ss = web.arg("ssid").c_str(), pw = web.arg("pass").c_str(), have;
  { Lock l; have = active.ssid; }
  if (hot && ss.empty() && have.empty()) return formPage("Falta escolher a rede Wi-Fi.");
  {
    Lock l;
    gotIcal = i; gotToken = t; gotName = n;
    gotSsid = hot ? ss : ""; gotPass = pw;
    gotBright = hot ? constrain(web.arg("luz").toInt(), 30, 100) : -1;
    gotRest = constrain(web.arg("repouso").toInt(), 1, 30);
  }
  page("<h1>Guardado</h1><p>Podes fechar esta página. A moldura está a confirmar as ligações.</p>");
  for (int k = 0; k < 40; k++) web.handleClient(), delay(10);  // deixa a página chegar antes de desligar a rede
  portalOn = false;                              // o código só serve uma vez
  hotOn = false;
  portalNew = true;
}

// ---------- atualização por Wi-Fi ----------
static bool updAuth, updSent;
static const char *updFail;
static void setUpdError(const char *e) { Lock l; updError = e ? e : ""; }
static void updatePage() {
  if (!viaHot() && !web.hasArg("k"))
    return page("<h1>Atualizar a moldura</h1><form action=/update><label for=k>Código no ecrã</label>"
                "<input id=k name=k inputmode=numeric maxlength=6 autocomplete=off autofocus><button>Continuar</button></form>");
  if (!keyOk()) return;
  if (!viaHot() && !updOn) return page("<h1>Atualizar a moldura</h1><p>Na moldura, abre Definições e toca em Update.</p>", 403);
  page("<h1>Atualizar a moldura</h1><p>Versão atual: " FW_VERSION ".</p>"
       "<form method=post enctype=multipart/form-data action='/update?k=" + String(portalKey.load()) + "' "
       "onsubmit=\"b.disabled=true;b.textContent='A enviar. Não feches a página.'\">"
       "<label for=f>Ficheiro firmware.bin</label><p>No PC, está na pasta do projeto, em <b>.pio/build/moldura</b>.</p>"
       "<input id=f name=f type=file accept=.bin required><button id=b>Atualizar</button></form>"
       "<p style='margin-top:20px'>Demora cerca de um minuto. As definições mantêm-se.</p>");
}
static void updateData() {                       // chamada a cada bocado do ficheiro
  HTTPUpload &u = web.upload();
  if (u.status == UPLOAD_FILE_START) {
    updSent = false;
    updAuth = (updOn || viaHot()) && authed();
    if (!updAuth) return;
    setUpdError(nullptr);
    updFail = otaBegin();
    if (!updFail) updPct = 0;
  } else if (!updAuth || updFail) {
    return;
  } else if (u.status == UPLOAD_FILE_WRITE) {
    beatNet = millis();
    updFail = otaWrite(u.buf, u.currentSize);
    int all = web.clientContentLength();
    updPct = all > 0 ? std::min(100, int((u.totalSize + u.currentSize) * 100LL / all)) : 0;
    delay(1);
  } else if (u.status == UPLOAD_FILE_END) {
    updFail = otaEnd();
    updSent = !updFail;
  } else {
    otaAbort();
    updFail = "A transferência foi interrompida. Tenta outra vez.";
  }
  if (updFail) setUpdError(updFail), updPct = -1;
}
static void updateDone() {
  if (!updAuth) { web.send(403, "text/plain; charset=utf-8", "Código errado ou expirado. Na moldura, toca outra vez em Update."); return; }
  if (!updSent) {
    String e = updFail ? updFail : "Não recebi nenhum ficheiro.";
    page("<h1>Não atualizou</h1><p>" + e + "</p><p>A moldura continua com a versão que tinha.</p>"
         "<p><a href='/update?k=" + String(portalKey.load()) + "'>Tentar outra vez</a></p>", 400);
    return;
  }
  updSent = false;
  page("<h1>Atualizada</h1><p>A moldura está a reiniciar. Podes fechar esta página.</p>");
  updPct = 101;
  for (int k = 0; k < 150; k++) web.handleClient(), delay(10);
  ESP.restart();
}
#ifdef UPDATE_REPO
static bool newer(const char *a, const char *b) {
  int x = 0, y = 0, p = 0, q = 0;
  return sscanf(a, "%d.%d", &x, &y) == 2 && sscanf(b, "%d.%d", &p, &q) == 2 && (x != p ? x > p : y > q);
}
// quiet: de noite, sozinha. Não mostra nada e não repete uma versão que já teve de ser desfeita.
// answered: o GitHub respondeu e ficou tudo tratado; não é preciso voltar a tentar hoje.
static const char *fetchUpdate(std::string &ver, bool quiet = false, bool *answered = nullptr) {
  static std::string fail;
  auto net = [&](const char *what, int code) {
    fail = std::string("Não consegui ") + what + " (" + (code ? std::to_string(code) : netWhy) + ", " + std::to_string(int(WiFi.RSSI())) +
           " dBm, " + std::to_string(int(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024)) + " kB). Tenta outra vez ou usa o PC.";
    return fail.c_str();
  };
  const std::string base = "https://github.com/" UPDATE_REPO "/releases/latest/download/";
  if (WiFi.status() != WL_CONNECTED) return "Sem Wi-Fi.";
  int c = 0;
  for (int i = 0; i < 5 && c != 200; i++) {      // são três ligações seguidas: com sinal fraco, uma falha é normal
    if (i) delay(1500 * i);
    ver.clear();
    c = get(base + "version.txt", "", [&](const char *d, int n) { if (ver.size() < 16) ver.append(d, n); });
    if (c == 404) break;
  }
  if (c == 404) return "Ainda não há nenhuma versão publicada.";
  if (c != 200) return net("ver se há versão nova", c);
  int a, b;
  if (sscanf(ver.c_str(), "%d.%d", &a, &b) != 2) return "O GitHub respondeu, mas sem o número da versão. Tenta outra vez.";
  const std::string clean = std::to_string(a) + "." + std::to_string(b);
  if (quiet && otaRolledBack() && clean == prefs.getString("tentada", "").c_str()) { *answered = true; return "Esta versão já falhou aqui."; }
  if (!newer(ver.c_str(), FW_VERSION)) {
    if (answered) *answered = true;
    fail = "Já tens a versão mais recente. No GitHub está a " + std::to_string(a) + "." + std::to_string(b) + ".";
    return fail.c_str();
  }
  prefs.putString("tentada", clean.c_str());
  const char *e = nullptr;
  for (int i = 0; i < 4; i++) {
    if (i) delay(3000);
    e = otaBegin();
    if (e) return e;
    int64_t all = 0, got = 0;
    if (!quiet) updPct = 0;
    c = get(base + "firmware.bin", "", [&](const char *d, int n) {
      if (!e) e = otaWrite((const uint8_t *)d, n);
      got += n;
      if (all > 0 && !quiet) updPct = int(got * 100 / all);
      delay(1);
    }, &all);
    if (e) { otaAbort(); return e; }
    if (c == 200) return otaEnd();
    otaAbort();
  }
  return net("descarregar a versão nova", c);
}
static void doFetch() {
  std::string v;
  const char *e = fetchUpdate(v);
  if (e) { setUpdError(e); updPct = -1; return; }
  updPct = 101;
  delay(2500);
  ESP.restart();
}
static void doNight(NightUpdate &n, ts_t now) {
  std::string v;
  bool answered = false;
  const char *e = fetchUpdate(v, true, &answered);
  n.result(now, answered || !e);
  if (n.seen == now) prefs.putLong64("visto", now);
  if (e) return;
  prefs.putString("motivo", "update automático");
  prefs.putBool("calada", true);                 // arranca com a luz de repouso
  delay(100);
  ESP.restart();
}
#endif
static void hotStart() {
  doScan();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(hotSsid, hotPass);
  dns.start(53, "*", WiFi.softAPIP());           // faz a página abrir sozinha no telemóvel
}

// ---------- tarefas de rede ----------
static void connect(const std::string &s, const std::string &p) {
  WiFi.disconnect();
  WiFi.begin(s.c_str(), p.empty() ? nullptr : p.c_str());
}
static std::string todo(const View &v, ts_t now) {
  size_t f = v.upcoming.size(), d = v.duties.size();
  if (!f && !d) return v.last ? "sem serviços por fazer; acaba " + dayName(v.last, now) : std::string("sem nada do eCrew");
  return std::to_string(f) + (f == 1 ? " voo" : " voos") + " e " + std::to_string(d) + (d == 1 ? " outro serviço" : " outros serviços") +
         ", até " + dayName(v.last, now);
}
static void doTest() {
  { Lock l; tests = TestResult(); tests.cal = tests.fr24 = Link::Busy; }
  for (int i = 0; i < 250 && WiFi.status() != WL_CONNECTED; i++) delay(100);
  if (WiFi.status() != WL_CONNECTED) {
    Lock l;
    tests.cal = tests.fr24 = Link::Fail;
    tests.calMsg = "Não consegui ligar ao Wi-Fi. Confirma a rede e a password.";
    tests.fr24Msg = "Sem internet.";
    return;
  }
  for (int i = 0; i < 100 && !clockNow(); i++) delay(100);
  TestResult r;
  ts_t now = clockNow();
  Roster ro;
  if (!now) r.cal = Link::Fail, r.calMsg = "Não consegui acertar a hora pela internet.";
  else if (online.calendar(ro)) {
    r.cal = Link::Ok;
    const Flight *nx = nullptr;
    for (auto &f : ro.flights) if (f.sta > now) { nx = &f; break; }
    r.calMsg = nx ? "O próximo voo é " + nx->orig + " - " + nx->dest + ", " + dayName(nx->std, now) + " às " + hhmm(nx->std) + "."
                  : ro.last > now ? "Li a escala. Não tem voos, mas tem serviços até " + dayName(ro.last, now) + "."
                  : ro.last ? "Este calendário só tem escala até " + dayName(ro.last, now) + ". Exporta a nova no eCrew para este mesmo calendário."
                            : "Li o calendário, mas não tem nada do eCrew. Confirma se é o calendário certo.";
  } else {
    r.cal = Link::Fail;
    r.calMsg = online.lastCal == 404 || online.lastCal == 403 ? "O link foi recusado. Copia-o outra vez."
               : online.lastCal == 200 ? "Esse link não devolveu um calendário." : "Sem resposta do calendário. Tenta outra vez.";
  }
  { Lock l; tests.cal = r.cal; tests.calMsg = r.calMsg; }
  std::string tk = activeToken();
  if (tk.empty()) {
    std::vector<Pos> v;
    int c = online.open("reg=OE-LSQ", v);
    r.fr24 = c == 200 ? Link::Ok : Link::Fail;
    r.fr24Msg = c == 200 ? "adsb.lol a responder." : c == 429 ? "adsb.lol: limite diário atingido. Volta amanhã." : "Sem resposta da adsb.lol. Volto a tentar sozinha.";
  } else {
    int c = get("https://fr24api.flightradar24.com/api/usage", tk, [](const char *, int) {});
    r.fr24 = c == 200 ? Link::Ok : Link::Fail;
    r.fr24Msg = c == 200 ? "Token aceite." : c == 401 || c == 403 ? "Token recusado. Confirma se o copiaste inteiro."
                : c ? "Resposta inesperada (" + std::to_string(c) + ")." : "Sem resposta do Flightradar24.";
  }
  { Lock l; tests = r; }
  wantRefresh = true;
}

static void task(void *) {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  { std::string s, p; { Lock l; s = active.ssid; p = active.pass; } if (!s.empty()) connect(s, p); }
  configTzTime("WET0WEST,M3.5.0/1,M10.5.0", "pool.ntp.org", "time.google.com");
  web.on("/", HTTP_GET, [] { if (keyOk()) formPage(nullptr); });
  web.on("/guardar", HTTP_POST, savePage);
  web.on("/update", HTTP_GET, updatePage);
  web.on("/update", HTTP_POST, updateDone, updateData);
  web.onNotFound([] {
    if (!viaHot()) return web.send(404, "text/plain", "404");
    web.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/");
    web.send(302, "text/plain", "");
  });

  NightUpdate nightUpd;
  nightUpd.seen = prefs.getLong64("visto", 0);
  uint32_t joinAt = 0, lost = millis(), retry = millis(), slow = 0;
  bool served = false, hotUp = false;
  for (;; delay(portalOn || hotOn ? 5 : 50)) {
    beatNet = millis();
    if (int32_t(millis() - beatUi) > 120000) restartBecause("ecrã parado");
    if (wantScan.exchange(false)) doScan();
    if (wantHot.exchange(false)) hotStart(), hotUp = true;
    if (wantJoin.exchange(false)) {
      std::string s, p;
      { Lock l; s = joinSsid; p = joinPass; }
      connect(s, p);
      joinAt = millis();
    }
    bool up = WiFi.status() == WL_CONNECTED;
    if (joining) {
      if (wantJoin) continue;                    // pedido novo a chegar: o estado ainda é o da rede antiga
      std::string want;
      { Lock l; want = joinSsid; }
      if (up && millis() - joinAt > 300 && want == WiFi.SSID().c_str()) joinState = int(Link::Ok), joining = false;
      else if (millis() - joinAt > 20000) joinState = int(Link::Fail), joining = false;
      lost = millis();
      continue;
    }
    if (up) lost = millis();
    liveState = int(up ? Link::Ok : millis() - lost > 30000 ? Link::Fail : Link::Busy);
    if (!up && !hotUp && millis() - lost > 30000 && millis() - retry > 60000) {
      retry = millis();
      std::string s, p;
      { Lock l; s = active.ssid; p = active.pass; }
      if (!s.empty()) connect(s, p);
    }
    if (hotUp && hotOn) { if (!served) web.begin(), served = true; dns.processNextRequest(); web.handleClient(); continue; }
    if (portalOn && up) { if (!served) web.begin(), served = true; web.handleClient(); continue; }
    if (served) { for (int i = 0; i < 20; i++) web.handleClient(), delay(10); web.stop(); served = false; }
    if (hotUp) { dns.stop(); WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA); hotUp = false; }

    if (wantTest.exchange(false)) doTest();
#ifdef UPDATE_REPO
    if (wantFetch.exchange(false)) doFetch();
#endif
    if (millis() - slow < 1000) continue;
    slow = millis();
    ts_t now = clockNow();
    bool ready, autoUpd;
    { Lock l; ready = active.ready; autoUpd = active.autoUpd; tracker.hasToken = !active.token.empty(); }
    if (!now || !ready) continue;
    if (wantRefresh.exchange(false)) tracker.refreshNow();
    if (wantAll.exchange(false)) tracker.rereadAll();
    tracker.cfg.calendarMinutes = online.slowCal ? 15 : 5;  // calendário pesado: menos vezes
    if (up) tracker.tick(now);
    else tracker.offline(now);
    if (tracker.dirty) {
      tracker.dirty = false;
      prefs.putString("feitos", tracker.save().c_str());
    }
    View v = tracker.view(now);
    std::string i = (up ? "Ligada a " + std::string(WiFi.SSID().c_str()) + ", " + WiFi.localIP().toString().c_str() + ", sinal " + (WiFi.RSSI() > -60 ? "forte" : WiFi.RSSI() > -72 ? "médio" : "fraco") +
                        " " + std::to_string(int(WiFi.RSSI())) : std::string("Sem Wi-Fi"));
    i += "\nEscala lida " + (tracker.calOk ? "às " + hhmm(tracker.calOk) + ", " + todo(v, now) : std::string("ainda não")) + ".";
    if (tracker.hasToken) i += "\nCréditos gastos este mês: " + std::to_string(tracker.credits) + " de " + std::to_string(tracker.cfg.monthlyCredits) + ".";
    i += tracker.hasToken ? "\nPosições: Flightradar24." : "\nPosições: adsb.lol (ODbL).";
    if (tracker.apiError) i += " Último erro: " + (tracker.apiError > 0 ? std::to_string(tracker.apiError) : std::string("de rede")) + ".";
#ifdef UPDATE_REPO
    if (autoUpd && nightUpd.seen) i += " Updates vistos " + dayName(nightUpd.seen, now) + " às " + hhmm(nightUpd.seen) + ".";
#endif
    uint32_t up_ = millis() / 60000;
    i += "\nLigada há " + (up_ < 120 ? std::to_string(up_) + " min" : up_ < 2880 ? std::to_string(up_ / 60) + " h" : std::to_string(up_ / 1440) + " dias") +
         ", " + std::to_string(int(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024)) + " kB livres.";
    if (boardSlips()) i += " Ecrã acertado " + std::to_string(boardSlips()) + " vezes.";
    { Lock l; shown = v; info = i; }
#ifdef UPDATE_REPO
    if (up && autoUpd && nightUpd.due(now, v, idleUi / 1000, millis() / 1000)) doNight(nightUpd, now);
#endif
  }
}

// Só diz alguma coisa se o último arranque não foi normal
static std::string lastBoot() {
  if (!whyBoot.empty()) return " Reiniciou sozinha: " + whyBoot + ".";
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return " Arrancou ao ligar à corrente.";
    case ESP_RST_SW: return " Reiniciou depois de um update.";
    case ESP_RST_BROWNOUT: return " Reiniciou por falta de corrente.";
    case ESP_RST_PANIC: return " Reiniciou por erro do programa.";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return " Reiniciou por ter bloqueado.";
    default: return "";
  }
}

// ---------- o aparelho, visto pelos ecrãs ----------
struct Frame : Device {
  ts_t now() override { return clockNow(); }
  View view() override { Lock l; return shown; }
  void save() override {
    { Lock l; active = cfg; }
    prefs.putString("ssid", cfg.ssid.c_str());
    prefs.putString("pass", cfg.pass.c_str());
    prefs.putString("ical", cfg.ical.c_str());
    prefs.putString("token", cfg.token.c_str());
    prefs.putString("nome", cfg.name.c_str());
    prefs.putInt("brilho", cfg.bright);
    prefs.putInt("repouso", cfg.rest);
    prefs.putBool("pronta", cfg.ready);
    prefs.putBool("sozinha", cfg.autoUpd);
  }
  void setBacklight(int p) override { boardLight(p); }
  void wifiScan() override { scanDone = false; wantScan = true; }
  bool wifiNets(std::vector<WifiNet> &o) override {
    if (!scanDone) return false;
    Lock l;
    o = nets;
    return true;
  }
  void wifiJoin(const std::string &s, const std::string &p) override {
    { Lock l; joinSsid = s; joinPass = p; }
    joinState = int(Link::Busy);
    joinUi = true;
    wantJoin = true;
    joining = true;
  }
  bool joinUi = false;
  Link wifi() override {
    if (joinUi) {
      Link s = Link(joinState.load());
      if (s != Link::Busy) joinUi = false;
      return s;
    }
    return Link(liveState.load());
  }
  std::string portalStart() override {
    portalKey = 100000 + esp_random() % 900000;
    badKeys = 0;
    portalNew = false;
    portalOn = true;
    return "http://" + std::string(WiFi.localIP().toString().c_str()) + "/?k=" + std::to_string(portalKey.load());
  }
  void portalStop() override { portalOn = false; hotOn = false; updOn = false; }
  std::string updateStart(std::string &code) override {
    setUpdError(nullptr);
    std::string u = portalStart();
    updOn = true;
    code = std::to_string(portalKey.load());
    return u.substr(0, u.find("/?")) + "/update";
  }
#ifdef UPDATE_REPO
  bool updateOnline() override { return true; }
#else
  bool updateOnline() override { return false; }
#endif
  void updateFetch() override { if (updPct == -2) return; setUpdError(nullptr); updPct = -2; wantFetch = true; }
  int updatePct(std::string &e) override { { Lock l; e = updError; } return updPct; }
  std::string hotspotStart(std::string &s, std::string &p) override {
    snprintf(hotSsid, sizeof hotSsid, "Moldura-%04X", unsigned(ESP.getEfuseMac() >> 32) & 0xFFFF);
    snprintf(hotPass, sizeof hotPass, "%08u", unsigned(esp_random() % 100000000));
    s = hotSsid;
    p = hotPass;
    portalNew = false;
    hotOn = true;
    wantHot = true;
    return "192.168.4.1";
  }
  bool portalGot() override {
    if (!portalNew.exchange(false)) return false;
    bool newNet = false;
    {
      Lock l;
      if (!gotIcal.empty()) cfg.ical = gotIcal;
      if (!gotToken.empty()) cfg.token = gotToken;
      if (!gotName.empty()) cfg.name = gotName;
      if (!gotSsid.empty()) cfg.ssid = gotSsid, cfg.pass = gotPass, newNet = true;
      if (gotBright > 0) cfg.bright = gotBright, cfg.rest = gotRest;
      gotIcal.clear(); gotToken.clear(); gotName.clear(); gotSsid.clear(); gotPass.clear();
    }
    save();
    if (newNet) { { Lock l; joinSsid = cfg.ssid; joinPass = cfg.pass; } joinState = int(Link::Busy); wantJoin = true; joining = true; }
    return true;
  }
  void testStart() override { { Lock l; tests = TestResult(); tests.cal = tests.fr24 = Link::Busy; } wantTest = true; }
  TestResult test() override { Lock l; return tests; }
  void refresh() override { wantRefresh = true; }
  void rereadAll() override { wantAll = true; }
  void factoryReset() override {
    prefs.clear();
    WiFi.disconnect(true, true);
    delay(300);
    ESP.restart();
  }
  std::string status() override {
    std::string s = "Versão " FW_VERSION + std::string(otaRolledBack() ? ". A última atualização foi desfeita." : ".") + lastBoot();
    Lock l;
    return s + "\n" + info;
  }
};
static Frame frame;

Device &netDevice() {
  mx = xSemaphoreCreateMutex();
  prefs.begin("moldura", false);
  whyBoot = prefs.getString("motivo", "").c_str();
  if (!whyBoot.empty()) prefs.remove("motivo");
  Settings &c = frame.cfg;
  c.ssid = prefs.getString("ssid", "").c_str();
  c.pass = prefs.getString("pass", "").c_str();
  c.ical = prefs.getString("ical", "").c_str();
  c.token = prefs.getString("token", "").c_str();
  c.name = prefs.getString("nome", "").c_str();
  c.bright = prefs.getInt("brilho", 80);
  c.rest = prefs.getInt("repouso", 5);
  c.ready = prefs.getBool("pronta", false);
  c.autoUpd = prefs.getBool("sozinha", true);
  c.dim = prefs.getBool("calada", false);
  if (c.dim) prefs.remove("calada");
  frame.touch = boardHasTouch();
  tracker.load(prefs.getString("feitos", "").c_str());
  active = c;
  liveState = int(Link::Busy);
  return frame;
}
void netBegin() { beatNet = beatUi = millis(); xTaskCreatePinnedToCore(task, "rede", 16384, nullptr, 1, nullptr, 0); }
