#include "ui.h"

#include <algorithm>
#include <cstdlib>

#include "core/map.h"
#include "version.h"

#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
static void *big(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
#else
static void *big(size_t n) { return malloc(n); }
#endif

LV_FONT_DECLARE(b612_400_18) LV_FONT_DECLARE(b612_400_21)
LV_FONT_DECLARE(b612_700_27) LV_FONT_DECLARE(b612_700_40)

static const int W = 800, H = 480, PANEL = 328, MW = W - PANEL;
static Device *D;
static Screen scr;
static lv_obj_t *root;
static Theme T = NIGHT;
static bool night = true, resting = false;       // resting: brilho no mínimo
static const uint32_t AWAKE = 60000;             // tempo aceso depois de um toque, descolagem ou aterragem
static uint32_t shownAt, lastDraw;
static std::string pickSsid;
static bool pickOpen;

static MapView map;
static uint16_t *mapBase, *mapOut;
static lv_image_dsc_t mapImg;

// ---------- peças ----------
static lv_color_t C(uint32_t c) { return lv_color_hex(c); }

static lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, uint32_t col, int rad = 0) {
  lv_obj_t *o = lv_obj_create(p);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, C(col), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(o, rad, 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}
static lv_obj_t *text(lv_obj_t *p, const std::string &s, const lv_font_t *f, uint32_t col, int x, int y, int w = 0) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, s.c_str());
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, C(col), 0);
  lv_obj_set_pos(l, x, y);
  if (w) lv_obj_set_width(l, w), lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}
static void put(lv_obj_t *l, const std::string &s) {
  if (s != lv_label_get_text(l)) lv_label_set_text(l, s.c_str());
}
static lv_obj_t *button(lv_obj_t *p, const std::string &s, int x, int y, int w, int h, bool primary, lv_event_cb_t cb, void *u = nullptr) {
  lv_obj_t *b = lv_button_create(p);
  lv_obj_remove_style_all(b);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(b, C(primary ? T.route : T.border), 0);
  lv_obj_set_style_bg_color(b, C(T.coast), LV_STATE_PRESSED);
  lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, u);
  lv_obj_t *l = text(b, s, &b612_400_21, primary ? (night ? NIGHT.sea : 0xFFFFFF) : T.ink, 0, 0);
  lv_obj_center(l);
  return b;
}
static void spin(lv_obj_t *p, int x, int y, int s) {
  lv_obj_t *o = lv_spinner_create(p);
  lv_obj_set_size(o, s, s);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_style_arc_width(o, 4, 0);
  lv_obj_set_style_arc_width(o, 4, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(o, C(T.border), 0);
  lv_obj_set_style_arc_color(o, C(T.route), LV_PART_INDICATOR);
}
static std::string num(double v) {
  std::string s = std::to_string(long(v + .5));
  for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(i, " ");
  return s;
}
static void header(const char *title, const char *sub) {
  text(root, title, &b612_700_40, T.ink, 40, 32, 720);
  text(root, sub, &b612_400_21, T.soft, 40, 88, 720);
}
template <Screen S> static void go(lv_event_t *) { uiShow(S); }

// ---------- Wi-Fi ----------
static lv_obj_t *list_;
static bool scanning;

static void netClicked(lv_event_t *e) {
  auto *n = static_cast<WifiNet *>(lv_event_get_user_data(e));
  pickSsid = n->ssid;
  pickOpen = n->open;
  uiShow(Screen::Password);
}
static void rescan(lv_event_t *) { uiShow(Screen::Wifi); }
static void wifiBuild() {
  header(D->cfg.ready ? "Mudar de rede" : "Olá! Vamos ligar a moldura", "Escolhe a tua rede Wi-Fi. Só aparecem as de 2,4 GHz.");
  list_ = box(root, 40, 136, 720, 254, T.land, 8);
  lv_obj_add_flag(list_, LV_OBJ_FLAG_SCROLLABLE);
  spin(list_, 336, 100, 48);
  button(root, "Procurar outra vez", 40, 408, 240, 52, false, rescan);
  if (D->cfg.ready) button(root, "Voltar", 600, 408, 160, 52, false, go<Screen::Setup>);
  scanning = true;
  D->wifiScan();
}
static void wifiTick() {
  static std::vector<WifiNet> nets;
  std::vector<WifiNet> got;
  if (!scanning || !D->wifiNets(got)) return;
  scanning = false;
  nets = got;
  lv_obj_clean(list_);
  if (nets.empty()) text(list_, "Não encontrei nenhuma rede. Aproxima a moldura do router.", &b612_400_18, T.soft, 20, 20, 680);
  for (size_t i = 0; i < nets.size(); i++) {
    lv_obj_t *b = button(list_, "", 0, int(i) * 58, 720, 58, false, netClicked, &nets[i]);
    lv_obj_set_style_radius(b, 0, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(b, C(T.border), 0);
    lv_obj_t *l = text(b, nets[i].ssid, &b612_400_21, T.ink, 20, 16, 500);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_height(l, 28);
    if (nets[i].open) text(b, "sem password", &b612_400_18, T.soft, 530, 21);
    for (int k = 0; k < 4; k++) box(b, 664 + k * 9, 36 - k * 6, 6, 6 + k * 6, k < nets[i].bars ? T.ink : T.border, 1);
  }
}

// ---------- password ----------
static lv_obj_t *ta, *msg, *kb;
static bool joining;
static std::string triedPass;                    // a que se está a testar; a caixa pode mudar entretanto

static void join(lv_event_t *) {
  if (joining) return;
  joining = true;
  put(msg, "A ligar a " + pickSsid + "");
  D->wifiJoin(pickSsid, triedPass = lv_textarea_get_text(ta));
}
static void eye(lv_event_t *e) {
  lv_textarea_set_password_mode(ta, !lv_textarea_get_password_mode(ta));
  put(lv_obj_get_child(lv_event_get_target_obj(e), 0), lv_textarea_get_password_mode(ta) ? "Mostrar" : "Esconder");
}
static void kbStyle(lv_obj_t *k) {
  lv_obj_set_style_bg_color(k, C(T.sea), 0);
  lv_obj_set_style_bg_opa(k, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(k, 0, 0);
  lv_obj_set_style_pad_all(k, 6, 0);
  lv_obj_set_style_pad_gap(k, 6, 0);
  lv_obj_set_style_text_font(k, &b612_400_21, LV_PART_ITEMS);
  lv_obj_set_style_text_color(k, C(T.ink), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(k, C(T.land), LV_PART_ITEMS);
  lv_obj_set_style_bg_color(k, C(T.border), LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_text_color(k, C(T.ink), LV_PART_ITEMS | LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(k, C(T.coast), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_shadow_width(k, 0, LV_PART_ITEMS);
  lv_obj_set_style_radius(k, 6, LV_PART_ITEMS);
}
static void passBuild() {
  joining = false;
  lv_obj_t *t = text(root, pickSsid, &b612_700_27, T.ink, 40, 22, 520);
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_height(t, 34);
  msg = text(root, pickOpen ? "Rede sem password." : "Escreve a password da rede.", &b612_400_18, T.soft, 40, 62, 560);
  button(root, "Voltar", 640, 20, 120, 48, false, go<Screen::Wifi>);
  ta = lv_textarea_create(root);
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_password_mode(ta, true);
  lv_textarea_set_password_show_time(ta, 900);
  lv_textarea_set_max_length(ta, 63);
  lv_obj_set_pos(ta, 40, 98);
  lv_obj_set_size(ta, 430, 52);
  lv_obj_set_style_text_font(ta, &b612_400_21, 0);
  lv_obj_set_style_text_color(ta, C(T.ink), 0);
  lv_obj_set_style_bg_color(ta, C(T.land), 0);
  lv_obj_set_style_border_color(ta, C(T.coast), 0);
  lv_obj_set_style_border_width(ta, 1, 0);
  lv_obj_set_style_border_color(ta, C(T.ink), LV_PART_CURSOR | LV_STATE_FOCUSED);
  lv_obj_add_state(ta, LV_STATE_FOCUSED);
  button(root, "Mostrar", 482, 98, 128, 52, false, eye);
  button(root, "Ligar", 622, 98, 138, 52, true, join);
  kb = lv_keyboard_create(root);
  lv_obj_set_size(kb, W, 312);
  lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
  kbStyle(kb);
  lv_keyboard_set_textarea(kb, ta);
  lv_obj_add_event_cb(kb, join, LV_EVENT_READY, nullptr);
}
static void passTick() {
  if (!joining) return;
  Link l = D->wifi();
  if (l == Link::Fail) {
    joining = false;
    put(msg, "Não consegui ligar. Confirma a password e tenta outra vez.");
    lv_obj_set_style_text_color(msg, C(T.route), 0);
  } else if (l == Link::Ok) {
    D->cfg.ssid = pickSsid;
    D->cfg.pass = triedPass;
    D->save();
    uiShow(D->cfg.ready ? Screen::Setup : Screen::Phone);
  }
}

// ---------- telemóvel (QR) ----------
static void phoneBuild() {
  std::string url = D->portalStart();
  header(D->cfg.ready ? "Calendário" : "Agora, o calendário", "O link é comprido, por isso cola-o no telemóvel.");
  lv_obj_t *card = box(root, 40, 146, 250, 250, 0xFFFFFF, 8);
  lv_obj_t *qr = lv_qrcode_create(card);
  lv_qrcode_set_size(qr, 218);
  lv_qrcode_set_dark_color(qr, C(0x000000));
  lv_qrcode_set_light_color(qr, C(0xFFFFFF));
  lv_qrcode_update(qr, url.c_str(), url.size());
  lv_obj_center(qr);
  text(root, "1.  Liga o telemóvel à rede " + D->cfg.ssid + ".\n\n2.  Aponta a câmara a este código.\n\n"
             "3.  Cola lá o link do calendário.",
       &b612_400_21, T.ink, 330, 146, 430);
  text(root, "Sem câmara? Abre " + url, &b612_400_18, T.soft, 330, 368, 430);
  button(root, "Voltar", 40, 412, 160, 48, false, D->cfg.ready ? go<Screen::Setup> : go<Screen::Wifi>);
  if (!D->cfg.ical.empty()) button(root, "Continuar", 580, 412, 180, 48, true, go<Screen::Test>);
}

// ---------- configuração sem toque ----------
static void hotspotBuild() {
  std::string ssid, pass, url = D->hotspotStart(ssid, pass), q = "WIFI:T:WPA;S:" + ssid + ";P:" + pass + ";;";
  header(D->cfg.ready ? "Mudar a configuração" : "Olá! Vamos ligar a moldura", "Só precisas do telemóvel.");
  lv_obj_t *card = box(root, 40, 146, 290, 290, 0xFFFFFF, 8);
  lv_obj_t *qr = lv_qrcode_create(card);
  lv_qrcode_set_size(qr, 254);
  lv_qrcode_set_dark_color(qr, C(0x000000));
  lv_qrcode_set_light_color(qr, C(0xFFFFFF));
  lv_qrcode_update(qr, q.c_str(), q.size());
  lv_obj_center(qr);
  text(root, "1.  Aponta a câmara e aceita ligar à rede " + ssid + ".\n\n2.  A página abre sozinha. Se não abrir, vai a " + url +
             ".\n\n3.  Escolhe o Wi-Fi de casa e cola o link do calendário.",
       &b612_400_21, T.ink, 366, 146, 394);
  text(root, "Password da rede: " + pass, &b612_400_18, T.soft, 366, 410, 394);
}

// ---------- teste ----------
static lv_obj_t *tIcon[2], *tMsg[2], *tNext;
static void testBuild() {
  header("A confirmar as ligações", "");
  const char *n[] = {"Calendário", D->cfg.token.empty() ? "Posição dos aviões" : "Flightradar24"};
  for (int i = 0; i < 2; i++) {
    lv_obj_t *r = box(root, 40, 124 + i * 128, 720, 112, T.land, 8);
    tIcon[i] = box(r, 24, 32, 48, 48, T.land);
    spin(tIcon[i], 0, 0, 48);
    text(r, n[i], &b612_700_27, T.ink, 100, 18);
    tMsg[i] = text(r, "A verificar", &b612_400_18, T.soft, 100, 58, 600);
  }
  if (!D->touch) { tNext = nullptr; D->testStart(); return; }
  button(root, "Corrigir", 40, 408, 180, 52, false, go<Screen::Phone>);
  tNext = button(root, "Continuar", 560, 408, 200, 52, true, D->cfg.ready ? go<Screen::Home> : go<Screen::Prefs>);
  lv_obj_add_state(tNext, LV_STATE_DISABLED);
  D->testStart();
}
static void testTick() {
  static Link last[2];
  TestResult t = D->test();
  Link l[] = {t.cal, t.fr24};
  std::string m[] = {t.calMsg, t.fr24Msg};
  if (lv_tick_elaps(shownAt) < 150) last[0] = last[1] = Link::Idle;
  for (int i = 0; i < 2; i++) {
    if (l[i] == last[i] || l[i] == Link::Busy || l[i] == Link::Idle) continue;
    last[i] = l[i];
    lv_obj_clean(tIcon[i]);
    lv_obj_t *s = text(tIcon[i], l[i] == Link::Ok ? LV_SYMBOL_OK : LV_SYMBOL_CLOSE, &lv_font_montserrat_40,
                       l[i] == Link::Ok ? T.ink : T.route, 0, 0);
    lv_obj_center(s);
    put(tMsg[i], m[i]);
  }
  if (tNext) {
    if (t.cal == Link::Ok) lv_obj_remove_state(tNext, LV_STATE_DISABLED);
    return;
  }
  // sem toque, segue sozinha: para o mapa se correu bem, de volta ao telemóvel se não
  static uint32_t doneAt;
  if (t.cal == Link::Busy || t.cal == Link::Idle || t.fr24 == Link::Busy || t.fr24 == Link::Idle) { doneAt = lv_tick_get(); return; }
  if (lv_tick_elaps(doneAt) < (t.cal == Link::Ok ? 6000u : 15000u)) return;
  if (t.cal != Link::Ok) { uiShow(Screen::Hotspot); return; }
  D->cfg.ready = true;
  D->save();
  uiShow(Screen::Home);
}

// ---------- preferências ----------
static int lit = -1;
static void setLight(int p) {
  if (p != lit) D->setBacklight(lit = p);
}
static void bright(lv_event_t *e) {              // mostra logo o brilho que está a ser escolhido
  int &v = lv_event_get_user_data(e) ? D->cfg.rest : D->cfg.bright;
  setLight(v = lv_slider_get_value(lv_event_get_target_obj(e)));
}
static void prefsDone(lv_event_t *) {
  bool first = !D->cfg.ready;
  D->cfg.ready = true;
  D->save();
  uiShow(first ? Screen::Home : Screen::Setup);
}
static void prefsBuild() {
  header(D->cfg.ready ? "Brilho" : "Quase pronta", D->cfg.ready ? "" : "Podes mudar isto mais tarde nas definições.");
  const char *n[] = {"Aceso", "Em repouso"};
  const char *d[] = {"Durante 1 minuto, quando o avião descola ou aterra e quando tocas no ecrã.", "O resto do tempo. O ecrã nunca apaga."};
  for (int i = 0; i < 2; i++) {
    int y = 148 + i * 124;
    text(root, n[i], &b612_700_27, T.ink, 40, y);
    text(root, d[i], &b612_400_18, T.soft, 40, y + 38, 720);
    lv_obj_t *s = lv_slider_create(root);
    lv_slider_set_range(s, i ? 1 : 30, i ? 30 : 100);
    lv_slider_set_value(s, i ? D->cfg.rest : D->cfg.bright, LV_ANIM_OFF);
    lv_obj_set_pos(s, 316, y + 10);
    lv_obj_set_size(s, 430, 14);
    lv_obj_set_ext_click_area(s, 20);
    lv_obj_set_style_bg_color(s, C(T.border), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s, C(T.route), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, C(T.route), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 9, LV_PART_KNOB);
    lv_obj_add_event_cb(s, bright, LV_EVENT_VALUE_CHANGED, (void *)intptr_t(i));
  }
  button(root, D->cfg.ready ? "Guardar" : "Começar", 560, 408, 200, 52, true, prefsDone);
}

// ---------- ecrã principal ----------
static lv_obj_t *hLead, *hTitle, *hSub, *hLive, *hBar, *hA, *hB, *hAlt, *hAlt2, *hSpd, *hSpd2, *hFoot, *hMap, *hCity[2];
static lv_obj_t *halo(int i) {
  lv_obj_t *l = text(root, "", &b612_400_18, T.ink, 0, 0);
  lv_obj_set_style_bg_color(l, C(T.land), 0);
  lv_obj_set_style_bg_opa(l, LV_OPA_80, 0);
  lv_obj_set_style_radius(l, 4, 0);
  lv_obj_set_style_pad_hor(l, 7, 0);
  lv_obj_set_style_pad_ver(l, 2, 0);
  return hCity[i] = l;
}
static bool longPress, wakeOnly;                 // wakeOnly: este toque só serviu para acender
static void homeEvent(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_PRESSED) longPress = false, wakeOnly = resting;
  else if (wakeOnly) return;
  else if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {
    longPress = true;
    D->refresh();
    put(hFoot, "A reler a escala");
    lastDraw = lv_tick_get() + 1500;
  } else if (!longPress) uiShow(Screen::List);
}
static void homeBuild() {
  lv_obj_t *p = box(root, 0, 0, PANEL, H, T.land);
  box(root, PANEL - 1, 0, 1, H, T.coast);
  hLead = text(p, "", &b612_400_18, T.soft, 28, 26, 280);
  hTitle = text(p, "", &b612_700_40, T.ink, 28, 52, 286);
  hSub = text(p, "", &b612_400_21, T.ink, 28, 150, 286);
  lv_obj_set_style_text_line_space(hSub, 5, 0);
  hLive = box(p, 28, 246, 298, 130, T.land);
  lv_obj_t *track = box(hLive, 0, 0, 272, 6, T.sea, 3);
  hBar = box(track, 0, 0, 0, 6, T.route, 3);
  hA = text(hLive, "", &b612_400_18, T.soft, 0, 12);
  hB = text(hLive, "", &b612_400_18, T.soft, 0, 12);
  text(hLive, "Altitude", &b612_400_18, T.soft, 0, 47);
  text(hLive, "Velocidade", &b612_400_18, T.soft, 148, 47);
  hAlt = text(hLive, "", &b612_700_27, T.ink, 0, 70);
  hSpd = text(hLive, "", &b612_700_27, T.ink, 148, 70);
  hAlt2 = text(hLive, "", &b612_400_18, T.soft, 0, 102);
  hSpd2 = text(hLive, "", &b612_400_18, T.soft, 148, 102);
  hFoot = text(p, "", &b612_400_18, T.soft, 28, 400, 280);
  lv_obj_set_style_text_line_space(hFoot, 3, 0);
  hMap = lv_image_create(root);
  lv_obj_set_pos(hMap, PANEL, 0);
  halo(0);
  halo(1);
  lv_obj_t *hit = box(root, 0, 0, W, H, 0);
  lv_obj_set_style_bg_opa(hit, LV_OPA_TRANSP, 0);
  lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
  for (auto c : {LV_EVENT_PRESSED, LV_EVENT_LONG_PRESSED, LV_EVENT_CLICKED}) lv_obj_add_event_cb(hit, homeEvent, c, nullptr);
  lastDraw = 0;
}
static std::string dur(ts_t s) {
  int m = int((std::max<ts_t>(0, s) + 30) / 60);
  char b[24];
  if (m < 60) snprintf(b, sizeof b, "%d min", m);
  else snprintf(b, sizeof b, "%d h %02d", m / 60, m % 60);
  return b;
}
static std::string flightWhen(const Flight &f, ts_t now) { return cityOf(f.dest) + "\n" + dayName(f.std, now) + " às " + hhmm(f.std); }
static std::string dutyWhen(const Duty &d, ts_t now) {
  return d.start <= now ? "Até às " + hhmm(d.end) : dayName(d.start, now) + "\nDas " + hhmm(d.start) + " às " + hhmm(d.end);
}
// O standby aparece à frente do voo se começar primeiro. Com um voo marcado dentro do standby, manda o voo.
static bool dutyFirst(const View &v, const Flight &f, bool has, ts_t now) {
  if (v.duties.empty()) return false;
  const Duty &d = v.duties[0];
  return !has || (d.start <= now ? f.std >= d.end : d.start < (f.report ? f.report : f.std) && f.std >= d.end);
}
static void homeTick() {
  if (lastDraw && int32_t(lv_tick_get() - lastDraw) < 1000) return;
  bool fresh = !lastDraw;                          // ecrã acabado de construir
  lastDraw = lv_tick_get();
  ts_t now = D->now();
  View v = D->view();
  const Flight &f = v.flight;
  std::string lead, title, sub, foot, who = D->cfg.name;
  bool live = v.phase == Phase::Tracking && v.hasPos;
  bool duty = (v.phase == Phase::Waiting || v.phase == Phase::Idle) && dutyFirst(v, f, v.phase == Phase::Waiting, now);
  if (duty) {
    const Duty &d = v.duties[0];
    lead = d.start <= now ? (who.empty() ? "Agora" : "Agora, " + who) : who.empty() ? "Próximo serviço" : "Próximo serviço de " + who;
    title = d.name();
    sub = dutyWhen(d, now);
    if (v.phase == Phase::Waiting) sub += "\n\nDepois: " + flightWhen(f, now);
    else if (v.duties.size() > 1) sub += "\n\nDepois: " + v.duties[1].name() + "\n" + dayName(v.duties[1].start, now) + " às " + hhmm(v.duties[1].start);
    v.phase = Phase::Idle;                       // mapa sem rota
  } else switch (v.phase) {
    case Phase::Idle:
      title = now ? "Sem serviços marcados" : "A acertar a hora";
      if (now) sub = v.last ? "A escala neste calendário acaba " + dayName(v.last, now) + "."
                            : "A próxima escala aparece aqui depois de exportada.";
      break;
    case Phase::Waiting:
      lead = who.empty() ? "Próximo voo" : "Próximo voo de " + who;
      title = cityOf(f.dest);
      sub = "Parte de " + cityOf(f.orig) + "\n" + dayName(f.std, now) + " às " + hhmm(f.std);
      if (f.report) sub += "\nApresenta-se às " + hhmm(f.report);
      break;
    case Phase::Departing:
      lead = "A preparar a partida para";
      title = cityOf(f.dest);
      sub = "Parte às " + hhmm(f.std);
      if (now > f.std + 1200) {                    // sem alarmes: pode ser só um atraso ou falta de cobertura
        lead = who.empty() ? "Voo para" : "Voo de " + who + " para";
        sub = "Partida marcada: " + hhmm(f.std) + "\nChegada prevista: " + hhmm(f.sta);
      }
      break;
    case Phase::Tracking:
      lead = who.empty() ? "A caminho de" : who + " vai a caminho de";
      title = cityOf(f.dest);
      sub = v.eta - now > 60 ? "Aterra por volta das " + hhmm(v.eta) + "\nFaltam " + dur(v.eta - now) : "Quase a aterrar";
      if (v.pos.estimated) foot = "Posição aproximada.\n";
      break;
    case Phase::Landed:
      lead = who.empty() ? "Aterrou em" : who + " aterrou em";
      if (v.assumed) lead = who.empty() ? "Já deve ter aterrado em" : who + " já deve estar em";
      if (v.diverted) lead = who.empty() ? "Divergiu para" : who + " divergiu para";
      title = !v.diverted ? cityOf(f.dest) : v.divertedTo.empty() ? "outro aeroporto" : cityOf(v.divertedTo);
      sub = (v.assumed ? "Por volta das " : v.diverted ? "Aterrou às " : "Às ") + hhmm(v.landedAt);
      if (dutyFirst(v, v.next, v.hasNext, now)) sub += "\nA seguir: " + v.duties[0].name() + "\n" + dayName(v.duties[0].start, now) + " às " + hhmm(v.duties[0].start);
      else if (v.hasNext) sub += "\nA seguir: " + flightWhen(v.next, now);
      break;
  }
  if (v.phase == Phase::Waiting || v.phase == Phase::Idle) {
    if (v.duty == "LVE") foot += "Hoje está de férias.\n";
    else if (v.duty == "D/O") foot += "Hoje está de folga.\n";
    else if (!duty && v.duty.find("SB") != std::string::npos) foot += "Hoje está de standby.\n";
  }
  if (v.stale) foot += "A escala pode estar desatualizada.\n";
  if (D->wifi() == Link::Fail) foot = "Sem Wi-Fi. A tentar ligar\n";
  if (v.phase != Phase::Idle) {
    foot += f.num;
    std::string reg = v.hasPos && !v.pos.reg.empty() ? v.pos.reg : f.reg;
    if (!reg.empty()) foot += " · " + reg;
  }
  else if (duty) foot += v.duties[0].code;
  put(hLead, lead);
  put(hTitle, title);
  put(hSub, sub);
  put(hFoot, foot);
  lv_obj_update_layout(hTitle);
  lv_obj_update_layout(hLead);
  int top = 30 + lv_obj_get_height(hLead);
  lv_obj_set_y(hTitle, top);
  lv_obj_set_y(hSub, top + lv_obj_get_height(hTitle) + 12);
  lv_obj_update_layout(hFoot);
  lv_obj_set_y(hFoot, H - 24 - lv_obj_get_height(hFoot));

  // o mapa é o desenho mais pesado: só se refaz quando muda alguma coisa, ou de 10 em 10 segundos
  static uint32_t mapAt;
  static std::string mapKey;
  std::string mk = std::to_string(int(v.phase)) + f.num + std::to_string(v.pos.ts) + (night ? "n" : "d");
  if (fresh || mk != mapKey || lv_tick_elaps(mapAt) >= 10000) {
    mapKey = mk;
    mapAt = lv_tick_get();
    map.draw(v, now, T);
    lv_image_set_src(hMap, &mapImg);
    lv_obj_invalidate(hMap);
  }
  LL a, b, at;
  double trk;
  bool route = v.phase != Phase::Idle && airportLL(f.orig, a) && airportLL(f.dest, b);
  for (int i = 0; i < 2; i++) {
    if (!route) { lv_obj_add_flag(hCity[i], LV_OBJ_FLAG_HIDDEN); continue; }
    lv_obj_remove_flag(hCity[i], LV_OBJ_FLAG_HIDDEN);
    put(hCity[i], cityOf(i ? f.dest : f.orig));
    lv_obj_update_layout(hCity[i]);
    float x, y;
    map.xy(i ? b : a, x, y);
    bool up = (i ? b.lat > a.lat : a.lat > b.lat);
    int w = lv_obj_get_width(hCity[i]), px = PANEL + int(x) - w / 2, py = up ? int(y) - 36 : int(y) + 10;
    lv_obj_set_pos(hCity[i], std::max(PANEL + 6, std::min(W - 6 - w, px)), std::max(4, std::min(H - 30, py)));
  }
  if (!live) { lv_obj_add_flag(hLive, LV_OBJ_FLAG_HIDDEN); return; }
  lv_obj_remove_flag(hLive, LV_OBJ_FLAG_HIDDEN);
  if (route && MapView::plane(v, now, at, trk)) {
    double g = km(a, at), r = km(at, b);
    lv_obj_set_width(hBar, int(272 * g / std::max(1.0, g + r)));
    put(hA, cityOf(f.orig));
    put(hB, num(r) + " km");
    lv_obj_update_layout(hB);
    lv_obj_set_x(hB, 272 - lv_obj_get_width(hB));
  }
  put(hAlt, num(v.pos.alt * .3048) + " m");
  put(hAlt2, num(v.pos.alt) + " ft");
  put(hSpd, num(v.pos.gs * 1.852) + " km/h");
  put(hSpd2, num(v.pos.gs) + " kt");
}

// ---------- próximos voos ----------
struct Row { ts_t at = 0; std::string what, code; };
static std::vector<Row> listRows(const View &v) {
  std::vector<Row> rows;
  for (auto &f : v.upcoming) rows.push_back({f.std, cityOf(f.orig) + " - " + cityOf(f.dest), f.num});
  for (auto &d : v.duties) rows.push_back({d.start, d.name() + " até às " + hhmm(d.end), d.code});
  std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.at < b.at; });
  if (rows.size() > 16) rows.resize(16);         // os 16 mais próximos, voos e serviços por ordem
  return rows;
}
static std::string listKey(const std::vector<Row> &rows, ts_t now) {
  std::string k = dayName(now, 0);
  for (auto &r : rows) k += "|" + std::to_string((long long)r.at) + r.what + r.code;
  return k;
}
static std::string listShown;                    // o que a lista tem desenhado: só se refaz se mudar, para não saltar ao topo
static void listBuild() {
  text(root, "Próximos serviços", &b612_700_40, T.ink, 40, 26);
  if (D->touch) {
    button(root, "Definições", 440, 24, 164, 50, false, go<Screen::Setup>);
    button(root, "Voltar", 620, 24, 140, 50, true, go<Screen::Home>);
  }
  View v = D->view();
  ts_t now = D->now();
  lv_obj_t *l = box(root, 40, 96, 720, 342, T.land, 8);
  lv_obj_add_flag(l, LV_OBJ_FLAG_SCROLLABLE);
  if (now - v.calOk > 60) D->refresh();
  if (v.upcoming.empty() && v.duties.empty()) text(l, "Não há mais serviços na escala exportada.", &b612_400_21, T.soft, 24, 24, 660);
  text(root, D->cfg.token.empty() ? "Horas de Lisboa. Posições: adsb.lol (ODbL)." : "Horas de Lisboa. Posições: Flightradar24.",
       &b612_400_18, T.soft, 40, 446);
  int y = 0;
  std::vector<Row> rows = listRows(v);
  listShown = listKey(rows, now);
  for (auto &f : rows) {
    text(l, dayName(f.at, now), &b612_400_18, T.soft, 24, y + 24);
    text(l, hhmm(f.at), &b612_700_27, T.ink, 196, y + 17);
    lv_obj_t *r = text(l, f.what, &b612_400_21, T.ink, 296, y + 21, 294);
    lv_label_set_long_mode(r, LV_LABEL_LONG_DOT);
    lv_obj_set_height(r, 28);
    text(l, f.code, &b612_400_18, T.soft, 602, y + 24);
    box(l, 24, y + 71, 672, 1, T.border);
    y += 72;
  }
}

// ---------- definições ----------
static void resetAsk(lv_event_t *e) {
  lv_obj_t *l = lv_obj_get_child(lv_event_get_target_obj(e), 0);
  std::string s = lv_label_get_text(l);
  if (s[0] == 'R') put(l, "Tocar de novo apaga tudo");
  else D->factoryReset();
}
// ---------- atualização ----------
static lv_obj_t *uHow, *uRun, *uBar, *uPct, *uErr, *uBtns;
static bool uManual = false;
static void updateByPc(lv_event_t *) { uManual = true; uiShow(Screen::Update); }
static lv_obj_t *uAuto;
static const char *autoText() { return D->cfg.autoUpd ? "Sozinha: sim" : "Sozinha: não"; }
static void autoTap(lv_event_t *) {
  D->cfg.autoUpd = !D->cfg.autoUpd;
  put(uAuto, autoText());
  D->save();
}
static void updateBuild() {
  std::string code, err, url;
  bool busy = D->updatePct(err) >= 0;            // sem toque, a atualização começa no telemóvel
  bool online = D->touch && D->updateOnline() && !uManual;
  uManual = false;
  uBtns = nullptr;
  if (!busy && online) D->updateFetch();
  else if (!busy) url = D->updateStart(code);
  text(root, "Atualizar a moldura", &b612_700_40, T.ink, 40, 26);
  text(root, std::string("Versão atual: ") + FW_VERSION, &b612_400_21, T.soft, 40, 80);
  uHow = box(root, 0, 124, W, 356, T.sea);
  if (online) {
    uErr = text(uHow, "A procurar uma versão nova", &b612_400_21, T.ink, 40, 36, 720);
    button(uHow, "Voltar", 40, 288, 160, 48, false, go<Screen::Setup>);
    uBtns = box(uHow, 216, 280, 220, 60, T.sea);
    button(uBtns, "Usar o PC", 0, 8, 200, 48, false, updateByPc);
    lv_obj_add_flag(uBtns, LV_OBJ_FLAG_HIDDEN);
    text(uHow, "Pode fazer isto sozinha, por volta das 3 da manhã, com a moldura ligada e sem voos por perto. Não acende o ecrã.",
         &b612_400_18, T.soft, 40, 196, 720);
    uAuto = lv_obj_get_child(button(uHow, autoText(), 540, 288, 220, 48, false, autoTap), 0);
  } else {
  text(uHow, "1.  No PC, na mesma rede Wi-Fi, abre no browser:", &b612_400_21, T.ink, 40, 0);
  text(uHow, url, &b612_700_27, T.ink, 76, 34);
  text(uHow, "2.  Escreve este código:", &b612_400_21, T.ink, 40, 88);
  text(uHow, code, &b612_700_40, T.route, 76, 120);
  text(uHow, "3.  Escolhe o ficheiro firmware.bin e carrega em Atualizar.", &b612_400_21, T.ink, 40, 186);
  uErr = text(uHow, "", &b612_400_18, T.route, 40, 226, 720);
  button(uHow, "Voltar", 40, 288, 160, 48, false, go<Screen::Setup>);
  }
  uRun = box(root, 0, 124, W, 356, T.sea);
  uPct = text(uRun, "", &b612_700_27, T.ink, 40, 40);
  lv_obj_t *track = box(uRun, 40, 92, 720, 14, T.border, 7);
  uBar = box(track, 0, 0, 0, 14, T.route, 7);
  text(uRun, "Não desligues a moldura.\nNo fim, reinicia sozinha.", &b612_400_21, T.soft, 40, 130, 720);
  lv_obj_add_flag(busy ? uHow : uRun, LV_OBJ_FLAG_HIDDEN);
}
static void updateTick() {
  std::string err;
  int p = D->updatePct(err);
  bool run = p >= 0;
  (run ? lv_obj_add_flag : lv_obj_remove_flag)(uHow, LV_OBJ_FLAG_HIDDEN);
  (run ? lv_obj_remove_flag : lv_obj_add_flag)(uRun, LV_OBJ_FLAG_HIDDEN);
  if (uBtns) {
    (p == -1 && !err.empty() ? lv_obj_remove_flag : lv_obj_add_flag)(uBtns, LV_OBJ_FLAG_HIDDEN);
    put(uErr, p == -1 && !err.empty() ? err : "A procurar uma versão nova");
  } else put(uErr, err);
  if (!run) return;
  lv_display_trigger_activity(nullptr);
  put(uPct, p > 100 ? "Pronta. A reiniciar" : "A gravar: " + std::to_string(p) + "%");
  lv_obj_set_width(uBar, 720 * std::min(p, 100) / 100);
}

static lv_obj_t *sStat, *sRef;
static uint32_t refAt, refDone;                  // quando se pediu e quando acabou
static ts_t refCal;
static void rereadTap(lv_event_t *) {
  if (refAt) return;
  refCal = D->view().calOk;
  refAt = lv_tick_get() | 1;
  refDone = 0;
  put(sRef, "A reler");
  D->rereadAll();
}
static void setupTick() {
  put(sStat, D->status());
  if (!refAt) return;
  if (!refDone) {
    bool ok = D->view().calOk > refCal;
    if (!ok && lv_tick_elaps(refAt) < 45000) return;
    put(sRef, ok ? "Está em dia" : "Sem resposta");
    refDone = lv_tick_get() | 1;
  } else if (lv_tick_elaps(refDone) > 3000) {
    refAt = 0;
    put(sRef, "Reler tudo");
  }
}
static void setupBuild() {
  text(root, "Definições", &b612_700_40, T.ink, 40, 26);
  button(root, "Voltar", 620, 24, 140, 50, true, go<Screen::Home>);
  refAt = 0;
  sRef = lv_obj_get_child(button(root, "Reler tudo", 410, 24, 190, 50, false, rereadTap), 0);
  button(root, "Rede Wi-Fi", 40, 96, 350, 56, false, go<Screen::Wifi>);
  button(root, "Calendário", 410, 96, 350, 56, false, go<Screen::Phone>);
  button(root, "Brilho", 40, 166, 350, 56, false, go<Screen::Prefs>);
  button(root, "Testar ligações", 410, 166, 350, 56, false, go<Screen::Test>);
  button(root, "Update", 40, 236, 350, 56, false, go<Screen::Update>);
  lv_obj_t *b = button(root, "Repor de fábrica", 410, 236, 350, 56, false, resetAsk);
  lv_obj_set_style_text_color(lv_obj_get_child(b, 0), C(T.route), 0);
  sStat = text(root, D->status(), &b612_400_18, T.soft, 40, 310, 720);
}

// ---------- geral ----------
void uiShow(Screen s) {
  bool open = scr == Screen::Phone || scr == Screen::Hotspot || scr == Screen::Update;
  if (open && s != scr && s != Screen::Update) D->portalStop();
  scr = s;
  shownAt = lv_tick_get();
  lv_obj_t *old = root;
  root = lv_obj_create(nullptr);
  lv_obj_remove_style_all(root);
  lv_obj_set_style_bg_color(root, C(T.sea), 0);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
  lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  switch (s) {
    case Screen::Hotspot: hotspotBuild(); break;
    case Screen::Wifi: wifiBuild(); break;
    case Screen::Password: passBuild(); break;
    case Screen::Phone: phoneBuild(); break;
    case Screen::Test: testBuild(); break;
    case Screen::Prefs: prefsBuild(); break;
    case Screen::Home: homeBuild(); break;
    case Screen::List: listBuild(); break;
    case Screen::Setup: setupBuild(); break;
    case Screen::Update: updateBuild(); break;
  }
  lv_screen_load(root);
  if (old) lv_obj_delete_async(old);
}

static void theme() {
  ts_t now = D->now();
  if (!now) return;
  int h = lisbon(now).h;
  bool n = h >= 20 || h < 8;
  if (n == night) return;
  night = n;
  T = n ? NIGHT : DAY;
  if (scr == Screen::Home || scr == Screen::List || scr == Screen::Setup) uiShow(scr);
}
// Descolou ou aterrou: conta como um toque, e o mapa fica à vista.
static void flightEvents() {
  static Phase last = Phase::Idle;
  static uint32_t at;
  if (lv_tick_elaps(at) < 1000) return;          // copiar o rasto todo dez vezes por segundo era desperdício
  at = lv_tick_get();
  Phase p = D->view().phase;
  if (p == last) return;
  last = p;
  if (p != Phase::Tracking && p != Phase::Landed) return;
  lv_display_trigger_activity(nullptr);
  if (scr == Screen::List) uiShow(Screen::Home);
}
// Só o mapa e a lista descansam. Ao configurar, o ecrã fica aceso.
static void light() {
  static uint32_t before;
  uint32_t idle = lv_display_get_inactive_time(nullptr);
  if (idle < before) D->cfg.dim = false;         // alguém tocou, ou o avião descolou ou aterrou
  before = idle;
  resting = D->cfg.ready && (scr == Screen::Home || scr == Screen::List) && (D->cfg.dim || idle > AWAKE);
  if (scr != Screen::Prefs) setLight(resting ? D->cfg.rest : D->cfg.bright);
}

void uiBegin(Device &d) {
  D = &d;
  mapBase = static_cast<uint16_t *>(big(MW * H * 2));
  mapOut = static_cast<uint16_t *>(big(MW * H * 2));
  map.begin(MW, H, mapBase, mapOut);
  mapImg.header.magic = LV_IMAGE_HEADER_MAGIC;
  mapImg.header.cf = LV_COLOR_FORMAT_RGB565;
  mapImg.header.w = MW;
  mapImg.header.h = H;
  mapImg.header.stride = MW * 2;
  mapImg.data_size = MW * H * 2;
  mapImg.data = reinterpret_cast<const uint8_t *>(mapOut);
  if (D->now()) { int h = lisbon(D->now()).h; night = h >= 20 || h < 8; T = night ? NIGHT : DAY; }
  setLight(D->cfg.ready && D->cfg.dim ? D->cfg.rest : D->cfg.bright);
  uiShow(D->cfg.ready ? Screen::Home : !D->touch ? Screen::Hotspot : D->cfg.ssid.empty() ? Screen::Wifi : Screen::Phone);
}

void uiTick() {
  static uint32_t last;
  if (lv_tick_elaps(last) < 100) return;
  last = lv_tick_get();
  theme();
  flightEvents();
  light();
  std::string err;
  if (scr != Screen::Update && D->updatePct(err) >= 0) uiShow(Screen::Update);
  switch (scr) {
    case Screen::Wifi: wifiTick(); break;
    case Screen::Password: passTick(); break;
    case Screen::Hotspot:
    case Screen::Phone: if (D->portalGot()) uiShow(Screen::Test); break;
    case Screen::Test: testTick(); break;
    case Screen::Update:
      updateTick();
      if (!D->touch && D->updatePct(err) < 0 && !err.empty() && lv_tick_elaps(shownAt) > 15000) uiShow(Screen::Hotspot);
      break;
    case Screen::Home:
      homeTick();
      if (!D->touch && resting && lv_tick_elaps(shownAt) > 50000) {   // sem toque, os próximos voos aparecem sozinhos
        View v = D->view();
        if (v.upcoming.size() + v.duties.size() > 1 && v.phase != Phase::Tracking && v.phase != Phase::Departing) uiShow(Screen::List);
        else shownAt = lv_tick_get();
      }
      break;
    case Screen::List:
      static uint32_t listAt;
      if (lv_tick_elaps(listAt) > 1000 && (listAt = lv_tick_get(), true) && listKey(listRows(D->view()), D->now()) != listShown) { uint32_t s = shownAt; uiShow(Screen::List); shownAt = s; }
      if (!D->touch) { if (lv_tick_elaps(shownAt) > 12000) uiShow(Screen::Home); break; }
      [[fallthrough]];
    case Screen::Setup: if (scr == Screen::Setup) setupTick(); if (lv_display_get_inactive_time(nullptr) > 60000) uiShow(Screen::Home); break;
    default: break;
  }
  // configuração esquecida a meio: volta ao mapa
  if (D->cfg.ready && scr != Screen::Home && lv_display_get_inactive_time(nullptr) > 600000) uiShow(Screen::Home);
}

void uiButton() {
  bool wasResting = resting;
  lv_display_trigger_activity(nullptr);
  if (wasResting || D->touch) return;                // só acende
  uiShow(scr == Screen::Hotspot && D->cfg.ready ? Screen::Home : Screen::Hotspot);
}
