#pragma once

#include <Arduino.h>

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>

#include "config.h"

class Authorizer {
public:
  Authorizer() = default;

  void begin() {
    beginBle();
  }

  void update(uint32_t now) {
    (void)now;
  }

  bool isConnected() const { return _connected; }

  void suspendForOta(uint32_t now) {
    if (_otaSuspended) {
      return;
    }

    _otaSuspended = true;
    _otaSuspendAtMs = now;
    BLEDevice::stopAdvertising();

    if (_connected && _server != nullptr) {
      _server->disconnect(_connectionHandle);
      Serial.println(F("BLE suspend requested for OTA."));
      return;
    }

    clearLinkState();
    Serial.println(F("BLE suspended for OTA."));
  }

  bool isReadyForOta(uint32_t now) const {
    if (!_otaSuspended || _connected || _bleStoppedForOta) {
      return false;
    }

    if (now < _otaSuspendAtMs) {
      return false;
    }

    return now - _otaSuspendAtMs >= Config::OTA_BLE_SETTLE_MS;
  }

  bool stopBleStackForOta() {
    if (!_otaSuspended) {
      return false;
    }

    if (_bleStoppedForOta) {
      return true;
    }

    Serial.println(F("BLE stack deinit for OTA."));
    clearLinkState();
    _presenceCharacteristic = nullptr;
    _presenceService = nullptr;
    _server = nullptr;
    BLEDevice::deinit(false);
    _bleStoppedForOta = true;
    _bleInitialized = false;
    return true;
  }

  void resumeAfterOta() {
    if (!_otaSuspended) {
      return;
    }

    _otaSuspended = false;
    _otaSuspendAtMs = 0;
    clearLinkState();

    if (_bleStoppedForOta || !_bleInitialized) {
      _bleStoppedForOta = false;
      beginBle();
      Serial.println(_bleInitialized ? F("BLE reinitialized after OTA.") : F("BLE reinit failed after OTA."));
      return;
    }

    BLEDevice::startAdvertising();
    Serial.println(F("BLE resumed after OTA."));
  }

private:
  class ServerCallbacks : public BLEServerCallbacks {
  public:
    explicit ServerCallbacks(Authorizer &owner) : _owner(owner) {}

    void onConnect(BLEServer *server) override { (void)server; }
    void onDisconnect(BLEServer *server) override { (void)server; }

#if defined(CONFIG_BLUEDROID_ENABLED)
    void onConnect(BLEServer *server, esp_ble_gatts_cb_param_t *param) override {
      (void)param;
      _owner.handleConnect(server->getConnId());
    }

    void onDisconnect(BLEServer *server, esp_ble_gatts_cb_param_t *param) override {
      (void)server;
      (void)param;
      _owner.handleDisconnect();
    }
#endif

#if defined(CONFIG_NIMBLE_ENABLED)
    void onConnect(BLEServer *server, ble_gap_conn_desc *desc) override {
      (void)server;
      if (desc != nullptr) {
        _owner.handleConnect(desc->conn_handle);
      }
    }

    void onDisconnect(BLEServer *server, ble_gap_conn_desc *desc) override {
      (void)server;
      (void)desc;
      _owner.handleDisconnect();
    }
#endif

  private:
    Authorizer &_owner;
  };

  void beginBle() {
    if (!BLEDevice::init(Config::BLE_DEVICE_NAME)) {
      Serial.println(F("BLE init failed."));
      _bleInitialized = false;
      return;
    }

    _bleInitialized = true;
    _bleStoppedForOta = false;

    _server = BLEDevice::createServer();
    _server->setCallbacks(&_serverCallbacks);

    _presenceService = _server->createService(kPresenceServiceUuid);
    _presenceCharacteristic = _presenceService->createCharacteristic(
        kPresenceCharacteristicUuid,
        BLECharacteristic::PROPERTY_READ);
    _presenceCharacteristic->setValue("alive");
    _presenceService->start();

    BLEAdvertising *advertising = BLEDevice::getAdvertising();
    advertising->addServiceUUID(kPresenceServiceUuid);
    advertising->setScanResponse(true);
    advertising->setMinPreferred(0x06);
    advertising->setMaxPreferred(0x12);

    BLEDevice::startAdvertising();
    Serial.println(F("BLE presence service ready and advertising."));
  }

  void handleConnect(uint16_t connHandle) {
    if (_otaSuspended) {
      if (_server != nullptr) {
        _server->disconnect(connHandle);
      }
      return;
    }

    _connected = true;
    _connectionHandle = connHandle;
    Serial.println(F("BLE_CONNECTED"));
    Serial.println(F("BLE connected."));
  }

  void handleDisconnect() {
    if (_otaSuspended) {
      clearLinkState();
      _otaSuspendAtMs = millis();
      Serial.println(F("BLE disconnected for OTA."));
      return;
    }

    clearLinkState();
    Serial.println(F("BLE_DISCONNECTED"));
    Serial.println(F("BLE disconnected."));
    if (_bleInitialized) {
      BLEDevice::startAdvertising();
    }
  }

  void clearLinkState() {
    _connected = false;
    _connectionHandle = 0;
  }

  static constexpr const char *kPresenceServiceUuid = "32a4b8f1-6511-4f76-a6f2-3e0d0fd2a001";
  static constexpr const char *kPresenceCharacteristicUuid = "32a4b8f1-6511-4f76-a6f2-3e0d0fd2a002";

  ServerCallbacks _serverCallbacks{*this};
  BLEServer *_server = nullptr;
  BLEService *_presenceService = nullptr;
  BLECharacteristic *_presenceCharacteristic = nullptr;
  uint16_t _connectionHandle = 0;
  bool _connected = false;
  bool _otaSuspended = false;
  bool _bleInitialized = false;
  bool _bleStoppedForOta = false;
  uint32_t _otaSuspendAtMs = 0;
};
