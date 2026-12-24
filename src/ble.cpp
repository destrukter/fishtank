#include "ble.h"
#include <NimBLEDevice.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy src/secrets.example.h to src/secrets.h and set your Bluetooth PIN"
#endif
static_assert(FISHTANK_PIN >= 100000 && FISHTANK_PIN <= 999999, "FISHTANK_PIN must have 6 digits");

namespace {
constexpr size_t CMD_LEN = 128;
struct Cmd { char text[CMD_LEN + 1]; };
QueueHandle_t queue;
NimBLECharacteristic* stateChr;
NimBLECharacteristic* gameChr;

class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer*, ble_gap_conn_desc* d) override {
    Serial.printf("ble: connected %s\r\n", NimBLEAddress(d->peer_ota_addr).toString().c_str());
  }
  void onDisconnect(NimBLEServer*, ble_gap_conn_desc*) override {
    Serial.println("ble: disconnected");
  }
  uint32_t onPassKeyRequest() override { return FISHTANK_PIN; }
  void onAuthenticationComplete(ble_gap_conn_desc* d) override {
    if (!d->sec_state.encrypted || !d->sec_state.authenticated) {
      Serial.println("ble: pairing failed, disconnecting");
      NimBLEDevice::getServer()->disconnect(d->conn_handle);
      return;
    }
    Serial.printf("ble: paired (bonded=%d)\r\n", d->sec_state.bonded);
  }
};

class CmdCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c) override {
    std::string v = c->getValue();
    Cmd cmd;
    size_t n = v.size() < CMD_LEN ? v.size() : CMD_LEN;
    memcpy(cmd.text, v.data(), n);
    cmd.text[n] = 0;
    if (xQueueSend(queue, &cmd, 0) != pdTRUE) Serial.println("ble: command queue full");
  }
};
}  // namespace

namespace ble {

void begin(const char* deviceName) {
  queue = xQueueCreate(8, sizeof(Cmd));
  NimBLEDevice::init(deviceName);
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  // Passkey entry: the tank "displays" a fixed PIN, the phone has to type it in.
  NimBLEDevice::setSecurityAuth(true, true, true);   // bonding, MITM protection, secure connections
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
  NimBLEDevice::setSecurityPasskey(FISHTANK_PIN);

  NimBLEServer* server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerCB());
  NimBLEService* svc = server->createService(SERVICE_UUID);

  NimBLECharacteristic* cmd = svc->createCharacteristic(
      CMD_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN, CMD_LEN);
  cmd->setCallbacks(new CmdCB());
  stateChr = svc->createCharacteristic(
      STATE_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN |
                      NIMBLE_PROPERTY::NOTIFY, 512);
  gameChr = svc->createCharacteristic(
      GAME_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN |
                     NIMBLE_PROPERTY::NOTIFY, 512);
  svc->start();

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(SERVICE_UUID);
  adv->setScanResponse(true);   // name goes in the scan response, the 128-bit UUID fills the packet
  adv->start();
  Serial.printf("ble: advertising as \"%s\"\r\n", deviceName);
}

bool nextCommand(char* out, size_t len) {
  Cmd cmd;
  if (xQueueReceive(queue, &cmd, 0) != pdTRUE) return false;
  strncpy(out, cmd.text, len - 1);
  out[len - 1] = 0;
  return true;
}

void publish(const String& json) {
  stateChr->setValue((const uint8_t*)json.c_str(), json.length());
  stateChr->notify();
}

void publishGame(const String& json) {
  if (json == gameChr->getValue().c_str()) return;   // unchanged: no notification
  gameChr->setValue((const uint8_t*)json.c_str(), json.length());
  gameChr->notify();
}

}  // namespace ble
