// Ecrã, toque, luz e botão da placa Guition JC8048W550 (ESP32-S3, 5", 800x480)
#pragma once
#include <cstdint>
bool boardBegin();                                // false se o ecrã não arrancar
void boardTick();                                // chamar no ciclo principal
uint32_t boardSlips();                           // vezes que o ecrã perdeu o passo e foi acertado
void boardDraw(int x1, int y1, int x2, int y2, const void *px);  // x2,y2 exclusivos
bool boardHasTouch();                             // a versão sem toque configura-se só pelo telemóvel
bool boardTouch(int &x, int &y);
bool boardButton();                               // botão BOOT, na parte de trás
void boardLight(int percent);
