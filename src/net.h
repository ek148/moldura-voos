// Wi-Fi, calendário, Flightradar24 e a página de configuração para o telemóvel.
// Corre numa tarefa própria: os pedidos à rede nunca param o ecrã.
#pragma once
#include "ui.h"
Device &netDevice();                              // lê a configuração guardada
void netBegin();
void restartBecause(const char *why);            // reinicia e guarda o motivo, para aparecer nas Definições
uint32_t netBeat();                              // última vez que a tarefa de rede deu sinal de vida
void uiBeat(uint32_t idleMs);                                   // o ciclo dos ecrãs dá sinal de vida
