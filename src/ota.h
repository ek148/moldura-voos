// Atualização por Wi-Fi: grava na metade livre da flash e só troca no fim, depois de verificada.
#pragma once
#include <cstddef>
#include <cstdint>

void otaBoot();                                  // no arranque: ao 3.º arranque falhado, volta à versão anterior
void otaConfirm();                               // chamar quando a versão nova já provou que funciona
bool otaRolledBack();                            // a última atualização falhou e foi desfeita
const char *otaBegin();                          // nullptr se correu bem; senão, a explicação do erro
const char *otaWrite(const uint8_t *data, size_t n);
const char *otaEnd();
void otaAbort();
