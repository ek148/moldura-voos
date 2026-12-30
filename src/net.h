// Wi-Fi, calendário, Flightradar24 e a página de configuração para o telemóvel.
// Corre numa tarefa própria: os pedidos à rede nunca param o ecrã.
#pragma once
#include "ui.h"
Device &netDevice();                              // lê a configuração guardada
void netBegin();
