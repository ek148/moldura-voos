// Quando procurar versões novas sozinha. Só decide; quem descarrega é a rede.
#pragma once
#include <algorithm>

#include "core.h"

struct NightUpdate {
  ts_t seen = 0;                                 // última vez que o GitHub respondeu (guardado entre arranques)
  ts_t next = 0;                                 // depois de uma falha, espera até aqui
  int fails = 0;

  // idle: segundos sem ninguém mexer; up: segundos ligada
  bool due(ts_t now, const View &v, uint32_t idle, uint32_t up) const {
    if (now < next || idle < 600 || up < 600) return false;
    if (v.phase == Phase::Tracking || v.phase == Phase::Departing || v.phase == Phase::Landed) return false;
    for (auto &f : v.upcoming) if (f.std > now - 3600 && f.std < now + 3600) return false;
    int h = lisbon(now).h;
    if (h >= 3 && h < 5 && now - seen > 3 * 3600) return true;   // uma vez por noite, mesmo que já tenha visto à tarde
    return now - seen > 26 * 3600;               // esteve desligada de noite: recupera assim que puder
  }
  void result(ts_t now, bool answered) {
    if (answered) seen = now, next = 0, fails = 0;
    else next = now + (20 * 60 << std::min(fails++, 4));   // 20 min, 40, 80... até 5 horas
  }
};
