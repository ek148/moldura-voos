#include "ota.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_ota_ops.h>

#include <string>

#include "core/marker.h"
#include "version.h"

// Vai dentro de cada firmware da moldura, para recusar ficheiros errados (bootloader.bin, outro projeto).
static const char MARK[] = "MOLDURA-VOOS-JC8048W550";
extern "C" __attribute__((used)) const char fwTag[] = "MOLDURA-VOOS-JC8048W550 " FW_VERSION;

// O Arduino confirmaria a versão nova logo ao ligar. Aqui só se confirma depois de funcionar (otaConfirm).
extern "C" bool verifyRollbackLater() { return true; }

static bool rolled = false, pending = false;

void otaBoot() {
  Preferences p;
  if (!p.begin("ota", false)) return;
  std::string want = p.getString("nova", "").c_str();
  rolled = p.getBool("desfeita", false);
  if (!want.empty()) {
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (want != run->label) {                    // o arranque já escolheu a versão anterior
      p.remove("nova");
      p.putBool("desfeita", rolled = true);
    } else {
      int n = p.getInt("tentativas", 0) + 1;
      p.putInt("tentativas", n);
      pending = true;
      const esp_partition_t *old = esp_ota_get_next_update_partition(nullptr);
      if (n > 2 && old && esp_ota_set_boot_partition(old) == ESP_OK) {
        p.end();
        ESP.restart();
      }
    }
  }
  p.end();
}

void otaConfirm() {
  if (!pending) return;
  pending = false;
  esp_ota_mark_app_valid_cancel_rollback();
  Preferences p;
  if (!p.begin("ota", false)) return;
  p.remove("nova");
  p.end();
}

bool otaRolledBack() { return rolled; }

static esp_ota_handle_t h;
static const esp_partition_t *part;
static bool open_ = false;
static MarkerFinder finder(MARK);

const char *otaBegin() {
  otaAbort();
  otaConfirm();                                  // se chegou aqui, a versão atual funciona
  finder = MarkerFinder(MARK);
  part = esp_ota_get_next_update_partition(nullptr);
  if (!part) return "Esta placa não tem espaço para atualizar por Wi-Fi.";
  if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) return "Não consegui preparar a memória.";
  open_ = true;
  return nullptr;
}
const char *otaWrite(const uint8_t *d, size_t n) {
  finder.feed(d, n);
  if (esp_ota_write(h, d, n) == ESP_OK) return nullptr;
  otaAbort();
  return "Esse ficheiro não é um programa da moldura. Escolhe o firmware.bin.";
}
const char *otaEnd() {
  if (!finder.found) {
    otaAbort();
    return "Esse ficheiro não é um programa da moldura. Escolhe o firmware.bin.";
  }
  open_ = false;
  if (esp_ota_end(h) != ESP_OK) return "O ficheiro chegou incompleto ou estragado. Tenta outra vez.";
  Preferences p;                                 // primeiro a nota, depois a troca
  if (!p.begin("ota", false)) return "Não consegui guardar as definições.";
  p.putString("nova", part->label);
  p.putInt("tentativas", 0);
  p.putBool("desfeita", false);
  bool ok = esp_ota_set_boot_partition(part) == ESP_OK;
  if (!ok) p.remove("nova");
  p.end();
  return ok ? nullptr : "Não consegui ativar a versão nova.";
}
void otaAbort() {
  if (open_) esp_ota_abort(h);
  open_ = false;
}
