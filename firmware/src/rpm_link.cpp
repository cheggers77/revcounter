#include "rpm_link.h"

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>

#include "config.h"

namespace {
volatile bool g_connected = false;
volatile uint16_t g_rpm = 0;
volatile uint32_t g_lastMs = 0;
volatile int g_speedKmh = -1;

class ServerCb : public BLEServerCallbacks {
  void onConnect(BLEServer *) override { g_connected = true; }
  void onDisconnect(BLEServer *) override {
    g_connected = false;
    BLEDevice::startAdvertising();  // let the phone reconnect
  }
};

class RpmCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    // getValue() is std::string on Arduino-ESP32 2.x and String on 3.x;
    // length() and operator[] work for both.
    auto v = c->getValue();
    if (v.length() >= 2) {
      g_rpm = (uint16_t)((uint8_t)v[0] | ((uint8_t)v[1] << 8));
      if (v.length() >= 4) {
        uint16_t s = (uint16_t)((uint8_t)v[2] | ((uint8_t)v[3] << 8));
        g_speedKmh = (s == 0xFFFF) ? -1 : (int)s;
      } else {
        g_speedKmh = -1;
      }
      g_lastMs = millis();
    }
  }
};
}  // namespace

namespace RpmLink {

void begin() {
  BLEDevice::init(BLE_DEVICE_NAME);
  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCb());

  BLEService *svc = server->createService(RPM_SERVICE_UUID);
  BLECharacteristic *ch = svc->createCharacteristic(
      RPM_CHAR_UUID,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  ch->setCallbacks(new RpmCb());
  svc->start();

  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(RPM_SERVICE_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
}

bool clientConnected() { return g_connected; }
uint16_t rpm() { return g_rpm; }
int speedKmh() { return g_speedKmh; }
uint32_t lastUpdateMs() { return g_lastMs; }

}  // namespace RpmLink
