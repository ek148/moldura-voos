// Ecrãs da moldura (LVGL). Não conhece o ESP32: fala com o aparelho por `Device`.
#pragma once
#include <lvgl.h>

#include "core/core.h"

struct Settings {
  std::string ssid, pass, ical, token, name;
  int bright = 80, rest = 5;                     // brilho aceso e brilho em repouso, em %; nunca apaga
  bool ready = false;                            // configuração inicial terminada
  bool autoUpd = true;                           // procura e instala versões novas de noite
  bool dim = false;                              // arrancou sozinha (update de noite): não acender o ecrã
};
struct WifiNet { std::string ssid; int bars; bool open; };
enum class Link { Idle, Busy, Ok, Fail };
struct TestResult { Link cal = Link::Idle, fr24 = Link::Idle; std::string calMsg, fr24Msg; };

struct Device {
  Settings cfg;
  bool touch = true;                             // false: tudo se configura no telemóvel
  virtual ~Device() {}
  virtual ts_t now() = 0;                        // 0 enquanto não houver hora certa
  virtual View view() = 0;
  virtual void save() = 0;
  virtual void setBacklight(int percent) = 0;
  virtual void wifiScan() = 0;
  virtual bool wifiNets(std::vector<WifiNet> &out) = 0;  // false enquanto procura
  virtual void wifiJoin(const std::string &ssid, const std::string &pass) = 0;
  virtual Link wifi() = 0;
  virtual std::string portalStart() = 0;         // endereço a abrir no telemóvel
  virtual void portalStop() = 0;
  virtual std::string updateStart(std::string &code) = 0;  // abre a página de atualização; devolve o endereço
  virtual int updatePct(std::string &error) = 0;           // -1: à espera; 0 a 100: a gravar; 101: pronta, vai reiniciar
  virtual bool updateOnline() = 0;                         // sabe onde ir buscar versões novas
  virtual void updateFetch() = 0;                          // procura e, se houver, instala; updatePct é -2 enquanto procura
  virtual std::string hotspotStart(std::string &ssid, std::string &pass) = 0;  // rede da própria moldura; devolve o endereço
  virtual bool portalGot() = 0;                  // true uma vez, quando chegam dados
  virtual void testStart() = 0;
  virtual TestResult test() = 0;
  virtual void refresh() = 0;                    // só a escala
  virtual void rereadAll() = 0;                  // escala e posição do avião, já
  virtual void factoryReset() = 0;
  virtual std::string status() = 0;
};

void uiBegin(Device &d);
void uiTick();                                   // chamar no ciclo principal
enum class Screen { Hotspot, Wifi, Password, Phone, Test, Prefs, Home, List, Setup, Update };
void uiShow(Screen s);
void uiButton();                                 // toque curto no botão de trás
