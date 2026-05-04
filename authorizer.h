#pragma once

#include <Arduino.h>

#if defined(ESP32)
#include <esp_arduino_version.h>
#include "sdkconfig.h"
#endif

#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEServer.h>
#include <BLEHIDDevice.h>
#include <BLESecurity.h>

#if defined(CONFIG_BLUEDROID_ENABLED)
#include <esp_gap_ble_api.h>
#endif

#if defined(CONFIG_NIMBLE_ENABLED)
#include <host/ble_store.h>
#endif

#include "config.h"
#include "storage.h"

class Authorizer {
public:
  explicit Authorizer(LockStorage &storage) : _storage(storage) {}

  void begin() {
    if (_storage.loadLastBondedPeer(_lastBondedPeer) && _lastBondedPeer.length() > 0) {
      Serial.print(F("Last bonded peer restored: "));
      Serial.println(_lastBondedPeer);
    }
    beginBle();
  }

  void update(uint32_t now) {
    updateBle(now);
  }

  bool startPairing() {
    if (_otaSuspended) {
      Serial.println(F("BLE pairing ignored during OTA."));
      return false;
    }

    if (!_bleInitialized) {
      Serial.println(F("BLE pairing requested while BLE is down. Reinitializing."));
      beginBle();
      if (!_bleInitialized) {
        return false;
      }
    }

    _pairingActive = true;

    if (_connected && _server != nullptr) {
      Serial.println(F("BLE pairing: disconnecting current client first."));
      _server->disconnect(_connectionHandle);
      return true;
    }

    BLEDevice::startAdvertising();
    Serial.println(F("BLE pairing advertising started."));
    return true;
  }

  void stopPairing() {
    _pairingActive = false;
    if (_bleInitialized && !_connected && !_otaSuspended) {
      BLEDevice::startAdvertising();
    }
  }

  bool isAuthorized() const { return _authorized; }
  bool isConnected() const { return _connected; }
  bool isPairingActive() const { return _pairingActive; }
  bool isBonded() const { return _bonded; }
  int getRSSI() const { return _lastRssi; }

  void requestReconnectAdvertising() {
    if (_otaSuspended || _pairingActive || _connected || !_bleInitialized) {
      return;
    }

    BLEDevice::startAdvertising();
    Serial.println(F("BLE reconnect advertising requested."));
  }

  void suspendForOta(uint32_t now) {
    if (_otaSuspended) {
      return;
    }

    _otaSuspended = true;
    _pairingActive = false;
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

    delete _hid;
    _hid = nullptr;
    _inputGamepad = nullptr;

    delete _security;
    _security = nullptr;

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

  void factoryReset() {
    _authorized = false;
    _connected = false;
    _pairingActive = false;
    _bonded = false;
    _lastRssi = Config::RSSI_UNKNOWN;
    _currentPeerId = "";
    _lastBondedPeer = "";
    _storage.clearPairingState();

#if defined(CONFIG_BLUEDROID_ENABLED)
    const int bondCount = esp_ble_get_bond_device_num();
    if (bondCount > 0) {
      esp_ble_bond_dev_t *bonds =
        static_cast<esp_ble_bond_dev_t *>(malloc(sizeof(esp_ble_bond_dev_t) * bondCount));
      if (bonds != nullptr) {
        int found = bondCount;
        if (esp_ble_get_bond_device_list(&found, bonds) == ESP_OK) {
          for (int index = 0; index < found; index++) {
            esp_ble_remove_bond_device(bonds[index].bd_addr);
          }
        }
        free(bonds);
      }
    }
#elif defined(CONFIG_NIMBLE_ENABLED)
    ble_store_util_delete_all(BLE_STORE_OBJ_TYPE_PEER_SEC, nullptr);
    ble_store_util_delete_all(BLE_STORE_OBJ_TYPE_OUR_SEC, nullptr);
    ble_store_util_delete_all(BLE_STORE_OBJ_TYPE_CCCD, nullptr);
#endif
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
    _lostPending = false;
    _lostSinceMs = 0;
    _lastRssi = Config::RSSI_UNKNOWN;
    _bonded = false;
    _lastDriftReportMs = 0;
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

    _connected = false;
    _lostPending = true;
    _lostSinceMs = millis();
    _connectionHandle = 0;
    Serial.println(F("BLE_LOST"));
    Serial.println(F("BLE disconnected; entering grace period."));
    if (_bleInitialized) {
      BLEDevice::startAdvertising();
    }
  }

#if defined(CONFIG_BLUEDROID_ENABLED)
  void handleConnect(uint16_t connHandle, const esp_bd_addr_t remoteAddress) {
    memcpy(_remoteAddress, remoteAddress, sizeof(_remoteAddress));
    _hasRemoteAddress = true;
    _currentPeerId = formatBdAddr(remoteAddress);
    handleConnect(connHandle);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    BLESecurity::startSecurity(_remoteAddress);
#endif
  }

  void handleGapEvent(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
    if (event == ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT && param->read_rssi_cmpl.status == ESP_BT_STATUS_SUCCESS) {
      _lastRssi = param->read_rssi_cmpl.rssi;
    }
  }

  void handleAuthenticationComplete(bool success) {
    if (_otaSuspended) {
      return;
    }

    _bonded = success;
    if (success) {
      persistCurrentPeer();
    }
    Serial.println(success ? F("BLE bonding complete.") : F("BLE bonding failed."));
  }
#endif

#if defined(CONFIG_NIMBLE_ENABLED)
  void handleConnect(ble_gap_conn_desc *desc) {
    if (desc == nullptr) {
      return;
    }

    _currentPeerId = formatBleAddr(desc->peer_id_addr);
    handleConnect(desc->conn_handle);
    _bonded = desc->sec_state.bonded || desc->sec_state.encrypted;
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    BLESecurity::startSecurity(desc->conn_handle);
#endif
  }

  void handleAuthenticationComplete(ble_gap_conn_desc *desc) {
    if (_otaSuspended) {
      return;
    }

    _bonded = desc != nullptr && (desc->sec_state.bonded || desc->sec_state.encrypted);
    if (_bonded && desc != nullptr) {
      _currentPeerId = formatBleAddr(desc->peer_id_addr);
      persistCurrentPeer();
    }
    Serial.println(_bonded ? F("BLE security complete.") : F("BLE security not confirmed."));
  }
#endif

private:
  class ServerCallbacks : public BLEServerCallbacks {
  public:
    explicit ServerCallbacks(Authorizer &owner) : _owner(owner) {}

    void onConnect(BLEServer *server) override { (void)server; }
    void onDisconnect(BLEServer *server) override { (void)server; }

#if defined(CONFIG_BLUEDROID_ENABLED)
    void onConnect(BLEServer *server, esp_ble_gatts_cb_param_t *param) override {
      _owner.handleConnect(server->getConnId(), param->connect.remote_bda);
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
      _owner.handleConnect(desc);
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

  class SecurityCallbacks : public BLESecurityCallbacks {
  public:
    explicit SecurityCallbacks(Authorizer &owner) : _owner(owner) {}

    uint32_t onPassKeyRequest() override {
      return Config::BLE_PAIRING_PASSKEY;
    }

    void onPassKeyNotify(uint32_t passKey) override {
      Serial.print(F("BLE passkey: "));
      Serial.println(passKey);
    }

    bool onSecurityRequest() override { return true; }
    bool onConfirmPIN(uint32_t pin) override { return pin == Config::BLE_PAIRING_PASSKEY; }

#if defined(CONFIG_BLUEDROID_ENABLED)
    void onAuthenticationComplete(esp_ble_auth_cmpl_t desc) override {
      _owner.handleAuthenticationComplete(desc.success);
    }
#endif

#if defined(CONFIG_NIMBLE_ENABLED)
    void onAuthenticationComplete(ble_gap_conn_desc *desc) override {
      _owner.handleAuthenticationComplete(desc);
    }
#endif

  private:
    Authorizer &_owner;
  };

#if defined(CONFIG_BLUEDROID_ENABLED)
  static void gapHandler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
    if (_instance != nullptr) {
      _instance->handleGapEvent(event, param);
    }
  }
#endif

  void beginBle() {
    _instance = this;

    if (!BLEDevice::init(Config::BLE_DEVICE_NAME)) {
      Serial.println(F("BLE init failed."));
      _bleInitialized = false;
      return;
    }

    _bleInitialized = true;
    _bleStoppedForOta = false;

    _security = new BLESecurity();
    _security->setCapability(ESP_IO_CAP_OUT);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    _security->setPassKey(true, Config::BLE_PAIRING_PASSKEY);
#if defined(ESP_LE_AUTH_REQ_SC_MITM_BOND)
    _security->setAuthenticationMode(ESP_LE_AUTH_REQ_SC_MITM_BOND);
#else
    _security->setAuthenticationMode(true, true, true);
#endif
    _security->setForceAuthentication(true);
#else
    _security->setStaticPIN(Config::BLE_PAIRING_PASSKEY);
#if defined(ESP_LE_AUTH_REQ_SC_MITM_BOND)
    _security->setAuthenticationMode(ESP_LE_AUTH_REQ_SC_MITM_BOND);
#elif defined(ESP_LE_AUTH_REQ_BOND_MITM)
    _security->setAuthenticationMode(ESP_LE_AUTH_REQ_BOND_MITM);
#else
    _security->setAuthenticationMode(ESP_LE_AUTH_BOND);
#endif
#endif
    _security->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
    _security->setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);

#if defined(CONFIG_BLUEDROID_ENABLED)
    _security->setKeySize(16);
    BLEDevice::setCustomGapHandler(gapHandler);
#endif
    BLEDevice::setSecurityCallbacks(&_securityCallbacks);

    _server = BLEDevice::createServer();
    _server->setCallbacks(&_serverCallbacks);
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3 && (!defined(CONFIG_BT_NIMBLE_EXT_ADV) || defined(CONFIG_BLUEDROID_ENABLED))
    _server->advertiseOnDisconnect(false);
#endif

    _hid = new BLEHIDDevice(_server);
    _hid->manufacturer()->setValue(Config::BLE_MANUFACTURER);
    _hid->pnp(0x02, 0xCafe, 0x4001, 0x0001);
    _hid->hidInfo(0x00, 0x01);
    _hid->reportMap(const_cast<uint8_t *>(HID_REPORT_MAP), sizeof(HID_REPORT_MAP));
    _inputGamepad = _hid->inputReport(1);
    _hid->setBatteryLevel(100);
    _hid->startServices();

    BLEAdvertising *advertising = BLEDevice::getAdvertising();
    advertising->setAppearance(HID_GAMEPAD);
    advertising->addServiceUUID(_hid->hidService()->getUUID());
    advertising->setScanResponse(true);
    advertising->setMinPreferred(0x06);
    advertising->setMaxPreferred(0x12);

    BLEDevice::startAdvertising();
    Serial.println(F("BLE HID authorizer ready and advertising for reconnect/pairing."));
  }

  void updateBle(uint32_t now) {
    if (_otaSuspended) {
      return;
    }

    if (_connected) {
      sendDriftReport(now);
      pollRssi(now);
      applyRssiHysteresis();
      return;
    }

    if (_lostPending && now - _lostSinceMs >= Config::DISCONNECT_GRACE_MS) {
      _lostPending = false;
      _authorized = false;
      _bonded = false;
      _lastRssi = Config::RSSI_UNKNOWN;
      Serial.println(F("BLE disconnect grace expired; unauthorized."));
    }
  }

  void pollRssi(uint32_t now) {
    if (now - _lastRssiPollMs < Config::RSSI_POLL_MS) {
      return;
    }
    _lastRssiPollMs = now;

#if defined(CONFIG_BLUEDROID_ENABLED)
    if (_hasRemoteAddress) {
      esp_ble_gap_read_rssi(_remoteAddress);
    }
#elif defined(CONFIG_NIMBLE_ENABLED)
    int8_t rssi = 0;
    if (ble_gap_conn_rssi(_connectionHandle, &rssi) == 0) {
      _lastRssi = rssi;
    }
#endif
  }

  void sendDriftReport(uint32_t now) {
    if (_inputGamepad == nullptr || now - _lastDriftReportMs < Config::HID_DRIFT_REPORT_MS) {
      return;
    }
    _lastDriftReportMs = now;

    static const int8_t driftX[] = {-1, 0, 1, 0};
    static const int8_t driftY[] = {0, 1, 0, -1};
    const uint8_t phase = _driftPhase++ & 0x03;

    GamepadReport report{1, driftX[phase], driftY[phase], 0};
    _inputGamepad->setValue(reinterpret_cast<uint8_t *>(&report), sizeof(report));
    _inputGamepad->notify();
  }

  void applyRssiHysteresis() {
    if (!_bonded) {
      _authorized = false;
      return;
    }

    if (_lastRssi == Config::RSSI_UNKNOWN) {
      return;
    }

    if (_authorized) {
      if (_lastRssi < Config::RSSI_EXIT_AUTHORIZED) {
        _authorized = false;
        Serial.println(F("BLE_LOST"));
        Serial.println(F("RSSI below exit threshold; unauthorized."));
      }
      return;
    }

    if (_lastRssi >= Config::RSSI_ENTER_AUTHORIZED) {
      _authorized = true;
      Serial.println(F("RSSI above enter threshold; authorized."));
    }
  }

  void clearLinkState() {
    _connected = false;
    _authorized = false;
    _lostPending = false;
    _bonded = false;
    _lastRssi = Config::RSSI_UNKNOWN;
    _lostSinceMs = 0;
    _lastRssiPollMs = 0;
    _lastDriftReportMs = 0;
    _connectionHandle = 0;
#if defined(CONFIG_BLUEDROID_ENABLED)
    _hasRemoteAddress = false;
#endif
  }

  void persistCurrentPeer() {
    if (_currentPeerId.length() == 0) {
      return;
    }

    _lastBondedPeer = _currentPeerId;
    if (_storage.saveLastBondedPeer(_lastBondedPeer)) {
      Serial.print(F("Last bonded peer saved: "));
      Serial.println(_lastBondedPeer);
    }
  }

#if defined(CONFIG_BLUEDROID_ENABLED)
  String formatBdAddr(const esp_bd_addr_t remoteAddress) const {
    char buffer[18];
    snprintf(buffer, sizeof(buffer), "%02X:%02X:%02X:%02X:%02X:%02X",
             remoteAddress[0], remoteAddress[1], remoteAddress[2],
             remoteAddress[3], remoteAddress[4], remoteAddress[5]);
    return String(buffer);
  }
#endif

#if defined(CONFIG_NIMBLE_ENABLED)
  String formatBleAddr(const ble_addr_t &addr) const {
    char buffer[18];
    snprintf(buffer, sizeof(buffer), "%02X:%02X:%02X:%02X:%02X:%02X",
             addr.val[5], addr.val[4], addr.val[3], addr.val[2], addr.val[1], addr.val[0]);
    return String(buffer);
  }
#endif

  inline static Authorizer *_instance = nullptr;

  LockStorage &_storage;
  ServerCallbacks _serverCallbacks{*this};
  SecurityCallbacks _securityCallbacks{*this};
  BLEServer *_server = nullptr;
  BLEHIDDevice *_hid = nullptr;
  BLECharacteristic *_inputGamepad = nullptr;
  BLESecurity *_security = nullptr;
  uint16_t _connectionHandle = 0;
#if defined(CONFIG_BLUEDROID_ENABLED)
  esp_bd_addr_t _remoteAddress = {0};
  bool _hasRemoteAddress = false;
#endif

  String _currentPeerId;
  String _lastBondedPeer;
  bool _connected = false;
  bool _authorized = false;
  bool _pairingActive = false;
  bool _lostPending = false;
  bool _bonded = false;
  bool _otaSuspended = false;
  bool _bleInitialized = false;
  bool _bleStoppedForOta = false;
  uint32_t _otaSuspendAtMs = 0;
  int _lastRssi = Config::RSSI_UNKNOWN;
  uint32_t _lostSinceMs = 0;
  uint32_t _lastRssiPollMs = 0;
  uint32_t _lastDriftReportMs = 0;
  uint8_t _driftPhase = 0;
};
