#include <Arduino.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>

#if defined(ESP32)
#include <esp_arduino_version.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>
#include "sdkconfig.h"
#endif

#include "actuator.h"
#include "authorizer.h"
#include "buzzer.h"
#include "config.h"
#include "ota_page.h"
#include "router.h"
#include "storage.h"

class ButtonSensor {
public:
  void begin() {
    pinMode(Config::PIEZO_BUTTON_PIN, Config::BUTTON_ACTIVE_LOW ? INPUT_PULLUP : INPUT_PULLDOWN);
    analogReadResolution(12);
    /*
    Serial.print(F("BUTTON_INPUT pin="));
    Serial.print(Config::PIEZO_BUTTON_PIN);
    Serial.print(F(" active_low="));
    Serial.println(Config::BUTTON_ACTIVE_LOW ? F("yes") : F("no"));
    */
  }

  bool read(uint32_t now) {
    const int rawValue = analogRead(Config::PIEZO_BUTTON_PIN);
    const int filteredValue = filter(rawValue);
    updateDebugPeaks(rawValue, filteredValue);

    if (!_calibrationStarted) {
      _calibrationStarted = true;
      _calibrationStartedMs = now;
    }

    if (now - _calibrationStartedMs < Config::BUTTON_CALIBRATION_MS) {
      sampleNoise(filteredValue, currentBaseline(), now, true);
      const int baseline = currentBaseline();
      const int noiseReference = currentNoiseReference();
      const int noiseSpan = currentNoiseSpan(baseline, noiseReference);
      logDebug(rawValue, filteredValue, baseline, noiseReference, noiseSpan,
               Config::BUTTON_THRESHOLD, Config::BUTTON_RELEASE_THRESHOLD, now, false);
      return false;
    }

    const int baseline = currentBaseline();
    const int noiseReference = currentNoiseReference();
    const int noiseSpan = currentNoiseSpan(baseline, noiseReference);
    const int signalDelta = absoluteSignalDelta(filteredValue, baseline);
    const int triggerLevel = max(
        Config::BUTTON_THRESHOLD,
        noiseSpan * Config::BUTTON_NOISE_TRIGGER_MULTIPLIER + Config::BUTTON_NOISE_TRIGGER_MIN_EXCESS);
    const int releaseLevel = max(
        Config::BUTTON_RELEASE_THRESHOLD,
        noiseSpan * Config::BUTTON_NOISE_RELEASE_MULTIPLIER + Config::BUTTON_NOISE_RELEASE_MIN_EXCESS);

    bool pressedEvent = false;
    const bool pressDetected = signalDelta > triggerLevel;
    const bool releaseDetected = signalDelta <= releaseLevel;

    if (!_pressed) {
      _releaseCandidate = false;

      if (pressDetected) {
        if (!_pressCandidate) {
          _pressCandidate = true;
          _pressCandidateSinceMs = now;
        }

        if (now - _pressCandidateSinceMs >= Config::BUTTON_PRESS_STABLE_MS &&
            now - _lastPressMs > Config::DEBOUNCE_MS) {
          _pressed = true;
          _pressCandidate = false;
          _lastPressMs = now;
          logPress(rawValue, filteredValue, baseline, noiseReference, noiseSpan, triggerLevel, releaseLevel);
          pressedEvent = true;
        }
      } else {
        _pressCandidate = false;
        sampleNoise(filteredValue, baseline, now, false);
      }
    } else {
      _pressCandidate = false;

      if (releaseDetected) {
        if (!_releaseCandidate) {
          _releaseCandidate = true;
          _releaseCandidateSinceMs = now;
        }

        if (now - _releaseCandidateSinceMs >= Config::BUTTON_RELEASE_STABLE_MS) {
          _pressed = false;
          _releaseCandidate = false;
          logRelease(rawValue, filteredValue, baseline, noiseReference, noiseSpan, triggerLevel, releaseLevel);
          sampleNoise(filteredValue, baseline, now, false);
        }
      } else {
        _releaseCandidate = false;

        if (now - _lastPressMs >= Config::BUTTON_STUCK_REBASE_MS) {
          rebaseNoise(filteredValue);
          _pressed = false;
          logRebase(rawValue, filteredValue, currentBaseline());
        }
      }
    }

    _lastRawValue = rawValue;
    _lastFilteredValue = filteredValue;
    logDebug(rawValue, filteredValue, baseline, noiseReference, noiseSpan, triggerLevel, releaseLevel, now, pressedEvent);
    return pressedEvent;
  }

private:
  static constexpr size_t kNoiseSampleCount =
      (Config::BUTTON_NOISE_WINDOW_MS / Config::BUTTON_NOISE_SAMPLE_MS) > 0
          ? (Config::BUTTON_NOISE_WINDOW_MS / Config::BUTTON_NOISE_SAMPLE_MS)
          : 1;

  int filter(int rawValue) {
    if (!_filterPrimed) {
      _filterPrimed = true;
      _filteredValue = rawValue;
      return _filteredValue;
    }

    _filteredValue = ((_filteredValue * 3) + rawValue + 2) / 4;
    return _filteredValue;
  }

  int currentBaseline() const {
    if (_noiseCount == 0) {
      return _filteredValue;
    }

    int baseline = Config::BUTTON_ACTIVE_LOW ? 0 : 4095;
    for (size_t i = 0; i < _noiseCount; ++i) {
      if (Config::BUTTON_ACTIVE_LOW) {
        if (_noiseSamples[i] > baseline) {
          baseline = _noiseSamples[i];
        }
      } else {
        if (_noiseSamples[i] < baseline) {
          baseline = _noiseSamples[i];
        }
      }
    }
    return baseline;
  }

  int currentNoiseReference() const {
    if (_noiseCount == 0) {
      return _filteredValue;
    }

    int reference = Config::BUTTON_ACTIVE_LOW ? 4095 : 0;
    for (size_t i = 0; i < _noiseCount; ++i) {
      if (Config::BUTTON_ACTIVE_LOW) {
        if (_noiseSamples[i] < reference) {
          reference = _noiseSamples[i];
        }
      } else {
        if (_noiseSamples[i] > reference) {
          reference = _noiseSamples[i];
        }
      }
    }
    return reference;
  }

  int currentNoiseSpan(int baseline, int reference) const {
    return baseline >= reference ? baseline - reference : reference - baseline;
  }

  int absoluteSignalDelta(int filteredValue, int baseline) const {
    if (Config::BUTTON_ACTIVE_LOW) {
      return baseline > filteredValue ? baseline - filteredValue : 0;
    }

    return filteredValue > baseline ? filteredValue - baseline : 0;
  }

  void sampleNoise(int filteredValue, int baseline, uint32_t now, bool force) {
    if (now - _lastNoiseSampleMs < Config::BUTTON_NOISE_SAMPLE_MS) {
      return;
    }

    _lastNoiseSampleMs = now;

    // Keep the rolling noise estimate clean: don't feed a sustained press back into it.
    if (!force && (_pressed || _pressCandidate)) {
      return;
    }

    if (!force && absoluteSignalDelta(filteredValue, baseline) > Config::BUTTON_RELEASE_THRESHOLD) {
      return;
    }

    const uint16_t sample = static_cast<uint16_t>(filteredValue);
    if (_noiseCount < kNoiseSampleCount) {
      _noiseSamples[_noiseCount++] = sample;
      _noiseSum += sample;
      return;
    }

    _noiseSum -= _noiseSamples[_noiseIndex];
    _noiseSamples[_noiseIndex] = sample;
    _noiseSum += sample;
    _noiseIndex = (_noiseIndex + 1) % kNoiseSampleCount;
  }

  void updateDebugPeaks(int rawValue, int filteredValue) {
    if (!_debugExtremesPrimed) {
      _debugExtremesPrimed = true;
      _debugPeakRawValue = rawValue;
      _debugPeakFilteredValue = filteredValue;
      return;
    }

    if (Config::BUTTON_ACTIVE_LOW) {
      if (rawValue < _debugPeakRawValue) {
        _debugPeakRawValue = rawValue;
      }

      if (filteredValue < _debugPeakFilteredValue) {
        _debugPeakFilteredValue = filteredValue;
      }
      return;
    }

    if (rawValue > _debugPeakRawValue) {
      _debugPeakRawValue = rawValue;
    }

    if (filteredValue > _debugPeakFilteredValue) {
      _debugPeakFilteredValue = filteredValue;
    }
  }

  void rebaseNoise(int filteredValue) {
    const uint16_t sample = static_cast<uint16_t>(filteredValue);
    _noiseSamples[0] = sample;
    _noiseSum = sample;
    _noiseCount = 1;
    _noiseIndex = 0;
    _pressCandidate = false;
    _releaseCandidate = false;
    _pressCandidateSinceMs = 0;
    _releaseCandidateSinceMs = 0;
  }

  void logPress(int rawValue,
                int filteredValue,
                int baseline,
                int noiseReference,
                int noiseSpan,
                int triggerLevel,
                int releaseLevel) const {
    /*
    Serial.print(F("BUTTON_PRESS raw="));
    Serial.print(rawValue);
    Serial.print(F(" filtered="));
    Serial.print(filteredValue);
    Serial.print(F(" baseline="));
    Serial.print(baseline);
    Serial.print(Config::BUTTON_ACTIVE_LOW ? F(" noise_floor=") : F(" noise_peak="));
    Serial.print(noiseReference);
    Serial.print(F(" noise_span="));
    Serial.print(noiseSpan);
    Serial.print(F(" delta="));
    Serial.print(absoluteSignalDelta(filteredValue, baseline));
    Serial.print(F(" trigger_delta="));
    Serial.print(triggerLevel);
    Serial.print(F(" release_delta="));
    Serial.print(releaseLevel);
    Serial.print(F(" pin="));
    Serial.println(Config::PIEZO_BUTTON_PIN);
    */
  }

  void logRelease(int rawValue,
                  int filteredValue,
                  int baseline,
                  int noiseReference,
                  int noiseSpan,
                  int triggerLevel,
                  int releaseLevel) const {
    /*
    Serial.print(F("BUTTON_ARMED raw="));
    Serial.print(rawValue);
    Serial.print(F(" filtered="));
    Serial.print(filteredValue);
    Serial.print(F(" baseline="));
    Serial.print(baseline);
    Serial.print(Config::BUTTON_ACTIVE_LOW ? F(" noise_floor=") : F(" noise_peak="));
    Serial.print(noiseReference);
    Serial.print(F(" noise_span="));
    Serial.print(noiseSpan);
    Serial.print(F(" delta="));
    Serial.print(absoluteSignalDelta(filteredValue, baseline));
    Serial.print(F(" trigger_delta="));
    Serial.print(triggerLevel);
    Serial.print(F(" release_delta="));
    Serial.println(releaseLevel);
    */
  }

  void logRebase(int rawValue, int filteredValue, int baseline) const {
    /*
    Serial.print(F("BUTTON_REBASE raw="));
    Serial.print(rawValue);
    Serial.print(F(" filtered="));
    Serial.print(filteredValue);
    Serial.print(F(" baseline="));
    Serial.println(baseline);
    */
  }

  void logDebug(int rawValue,
                int filteredValue,
                int baseline,
                int noiseReference,
                int noiseSpan,
                int triggerLevel,
                int releaseLevel,
                uint32_t now,
                bool force) {
    if (!force && now - _lastDebugLogMs < Config::BUTTON_DEBUG_LOG_MS) {
      return;
    }

    _lastDebugLogMs = now;
    /*
    Serial.print(F("BUTTON_DEBUG raw="));
    Serial.print(rawValue);
    Serial.print(F(" filtered="));
    Serial.print(filteredValue);
    Serial.print(Config::BUTTON_ACTIVE_LOW ? F(" valley_raw=") : F(" peak_raw="));
    Serial.print(_debugPeakRawValue);
    Serial.print(Config::BUTTON_ACTIVE_LOW ? F(" valley_filtered=") : F(" peak_filtered="));
    Serial.print(_debugPeakFilteredValue);
    Serial.print(F(" pin="));
    Serial.print(Config::PIEZO_BUTTON_PIN);
    Serial.print(F(" baseline="));
    Serial.print(baseline);
    Serial.print(Config::BUTTON_ACTIVE_LOW ? F(" noise_floor=") : F(" noise_peak="));
    Serial.print(noiseReference);
    Serial.print(F(" noise_span="));
    Serial.print(noiseSpan);
    Serial.print(F(" delta="));
    Serial.print(absoluteSignalDelta(filteredValue, baseline));
    Serial.print(F(" trigger_delta="));
    Serial.print(triggerLevel);
    Serial.print(F(" release_delta="));
    Serial.print(releaseLevel);
    Serial.print(F(" pressed="));
    Serial.print(_pressed ? F("yes") : F("no"));
    Serial.print(F(" press_candidate="));
    Serial.print(_pressCandidate ? F("yes") : F("no"));
    Serial.print(F(" release_candidate="));
    Serial.print(_releaseCandidate ? F("yes") : F("no"));
    Serial.print(F(" calibrating="));
    Serial.println((now - _calibrationStartedMs) < Config::BUTTON_CALIBRATION_MS ? F("yes") : F("no"));
    */
    _debugPeakRawValue = rawValue;
    _debugPeakFilteredValue = filteredValue;
    _debugExtremesPrimed = true;
  }

  bool _filterPrimed = false;
  bool _calibrationStarted = false;
  bool _pressed = false;
  bool _pressCandidate = false;
  bool _releaseCandidate = false;
  uint32_t _calibrationStartedMs = 0;
  uint32_t _lastPressMs = 0;
  uint32_t _lastNoiseSampleMs = 0;
  uint32_t _lastDebugLogMs = 0;
  uint32_t _pressCandidateSinceMs = 0;
  uint32_t _releaseCandidateSinceMs = 0;
  int _filteredValue = 0;
  int _lastRawValue = 0;
  int _lastFilteredValue = 0;
  bool _debugExtremesPrimed = false;
  int _debugPeakRawValue = 0;
  int _debugPeakFilteredValue = 0;
  uint16_t _noiseSamples[kNoiseSampleCount] = {};
  uint32_t _noiseSum = 0;
  size_t _noiseCount = 0;
  size_t _noiseIndex = 0;
};

class OtaService {
public:
  OtaService(Router &router, Actuator &actuator, Authorizer &authorizer, Buzzer &buzzer)
    : _router(router), _actuator(actuator), _authorizer(authorizer), _buzzer(buzzer), _server(Config::OTA_HTTP_PORT) {}

  void begin(uint32_t now) {
    _bootMs = now;
    inspectRunningAppState();

    if (!rollbackSupported()) {
      Serial.println(F("OTA disabled: need OTA partition scheme and bootloader rollback."));
      return;
    }

    _enabled = true;
    configureWebServer();
    WiFi.onEvent([this](WiFiEvent_t event, WiFiEventInfo_t info) {
      handleWiFiEvent(event, info);
    });
  }

  void update(uint32_t now) {
    confirmRunningApp(now);

    if (_cancelCollecting && now >= _cancelDeadlineMs) {
      resetCancelSequence();
    }

    if (_rebootScheduled && now >= _rebootAtMs) {
      Serial.println(F("OTA update applied. Rebooting."));
      ESP.restart();
    }

    if (_pendingStart) {
      advanceStart(now);
    }

    if (!_enabled || !_active) {
      return;
    }

    updateUnlock(now);

    const uint8_t stationCount = WiFi.softAPgetStationNum();
    if (stationCount > 0 && _lastStationCount == 0) {
      Serial.println(F("OTA client connected. Timeout paused."));
    } else if (stationCount == 0 && _lastStationCount > 0) {
      _deadlineMs = now + Config::OTA_WINDOW_MS;
      Serial.println(F("OTA last client disconnected. Timeout restarted."));
    }
    _lastStationCount = stationCount;

    if (_webReady) {
      _server.handleClient();
    }

    if (!_rebootScheduled) {
      signalOtaHeartbeat(now);
    }

    if (now - _lastApDebugMs >= Config::OTA_AP_DEBUG_PERIOD_MS) {
      _lastApDebugMs = now;
      logApDebug(F("periodic"));
    }

    if (!_rebootScheduled && stationCount == 0 && !_uploadInProgress && now >= _deadlineMs) {
      timeoutWindow();
    }
  }

  bool requestWindow(uint32_t now) {
    if (!_enabled) {
      Serial.println(F("OTA request rejected: rollback or partition setup is missing."));
      return false;
    }

    if (_pendingStart) {
      return true;
    }

    if (_active) {
      _deadlineMs = now + Config::OTA_WINDOW_MS;
      return true;
    }

    _router.setOtaMode(true);
    resetUnlockSequence();

    const bool lockAlreadyOpen = _actuator.isOpenConfirmed(now);
    _unlockPending = !lockAlreadyOpen;

    _authorizer.suspendForOta(now);
    _pendingStart = true;
    _startPhase = StartPhase::WAIT_BLE_OFF;
    _phaseStartedMs = now;
    _cancelArmMs = now + Config::OTA_CANCEL_GUARD_MS;

    if (lockAlreadyOpen) {
      Serial.println(F("OTA pending: lock already open, waiting for BLE shutdown."));
    } else {
      Serial.println(F("OTA pending: starting WiFi before lock open."));
    }
    return true;
  }

  bool blocksUserInput() const {
    return _pendingStart || _active;
  }

  void handlePress(uint32_t now) {
    if (!blocksUserInput()) {
      return;
    }

    _buzzer.shortBeep();
    Serial.println(F("OTA button press."));

    if (now < _cancelArmMs) {
      Serial.print(F("OTA cancel ignored during startup guard. Remaining ms: "));
      Serial.println(_cancelArmMs - now);
      return;
    }

    if (_uploadInProgress || _rebootScheduled) {
      Serial.println(F("OTA cancel ignored during active upload."));
      return;
    }

    if (!_cancelCollecting) {
      _cancelCollecting = true;
      _cancelPressCount = 0;
    }

    _cancelPressCount++;
    _cancelDeadlineMs = now + Config::MULTI_PRESS_WINDOW_MS;
    Serial.print(F("OTA cancel press count: "));
    Serial.println(_cancelPressCount);

    if (_cancelPressCount >= 2) {
      Serial.println(F("OTA cancel confirmed."));
      resetCancelSequence();
      cancelWindow();
    }
  }

private:
  enum class StartPhase {
    NONE,
    WAIT_BLE_OFF,
    WAIT_WIFI_OFF
  };

  static constexpr const char *kAuthRealm = "Ducati OTA";

  void resetUnlockSequence() {
    _unlockAttemptCount = 0;
    _unlockRetryAtMs = 0;
  }

  bool startUnlockAttempt(uint32_t now) {
    if (_unlockAttemptCount >= Config::MOVE_MAX_ATTEMPTS) {
      return false;
    }

    _unlockRetryAtMs = 0;
    _unlockAttemptCount++;
    Serial.print(F("OTA unlock attempt "));
    Serial.print(_unlockAttemptCount);
    Serial.print(F("/"));
    Serial.println(Config::MOVE_MAX_ATTEMPTS);
    return _actuator.open(now);
  }

  void cancelPendingStart(const __FlashStringHelper *reason) {
    _pendingStart = false;
    _startPhase = StartPhase::NONE;
    _unlockPending = false;
    resetUnlockSequence();
    _authorizer.resumeAfterOta();
    _router.setOtaMode(false);
    Serial.println(reason);
  }

  void finishUnlockFailure(const __FlashStringHelper *reason) {
    _unlockPending = false;
    resetUnlockSequence();
    _buzzer.errorDouble();
    Serial.println(reason);
  }

  void updateUnlock(uint32_t now) {
    if (!_unlockPending) {
      return;
    }

    if (_actuator.isBusy()) {
      return;
    }

    if (_actuator.isOpenConfirmed(now)) {
      _unlockPending = false;
      resetUnlockSequence();
      Serial.println(F("OTA unlock complete."));
      return;
    }

    if (_unlockAttemptCount >= Config::MOVE_MAX_ATTEMPTS) {
      finishUnlockFailure(F("OTA unlock failed; AP remains active."));
      return;
    }

    if (_unlockRetryAtMs == 0) {
      _unlockRetryAtMs = now + Config::MOVE_RETRY_DELAY_MS;
      Serial.print(F("OTA unlock retry scheduled in "));
      Serial.print(Config::MOVE_RETRY_DELAY_MS);
      Serial.println(F(" ms"));
      _buzzer.retryTripleHigh();
      return;
    }

    if (now < _unlockRetryAtMs) {
      return;
    }

    if (!startUnlockAttempt(now)) {
      finishUnlockFailure(F("OTA unlock retry failed to start; AP remains active."));
      return;
    }
  }

  void advanceStart(uint32_t now) {
    switch (_startPhase) {
      case StartPhase::WAIT_BLE_OFF:
        if (!_authorizer.isReadyForOta(now)) {
          return;
        }

        if (!_authorizer.stopBleStackForOta()) {
          cancelPendingStart(F("OTA AP start blocked: BLE stack deinit failed."));
          return;
        }

        WiFi.persistent(false);
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_OFF);
        _startPhase = StartPhase::WAIT_WIFI_OFF;
        _phaseStartedMs = now;
        Serial.println(F("BLE OFF. Preparing WiFi AP."));
        break;

      case StartPhase::WAIT_WIFI_OFF:
        if (now - _phaseStartedMs < Config::OTA_BLE_SETTLE_MS) {
          return;
        }

        _pendingStart = false;
        _startPhase = StartPhase::NONE;
        if (!startWindow(now)) {
          _unlockPending = false;
          resetUnlockSequence();
          Serial.println(F("OTA start failed after AP prep."));
          return;
        }

        if (_unlockPending) {
          if (!startUnlockAttempt(now)) {
            finishUnlockFailure(F("OTA unlock failed to start after AP launch."));
          } else {
            Serial.println(F("OTA unlock started after AP launch."));
          }
        }
        break;

      case StartPhase::NONE:
        _pendingStart = false;
        break;
    }
  }

  bool rollbackSupported() const {
#if defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
    return esp_ota_get_app_partition_count() >= 2
        && esp_ota_get_next_update_partition(nullptr) != nullptr;
#else
    return false;
#endif
  }

  void inspectRunningAppState() {
#if defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running == nullptr) {
      return;
    }

    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK) {
      return;
    }

    if (state == ESP_OTA_IMG_PENDING_VERIFY) {
      _awaitingValidation = true;
      Serial.println(F("OTA image pending validation."));
    }
#endif
  }

  void confirmRunningApp(uint32_t now) {
#if defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE)
    if (!_awaitingValidation || now - _bootMs < Config::OTA_CONFIRM_STABLE_MS) {
      return;
    }

    const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
      _awaitingValidation = false;
      Serial.println(F("OTA image marked valid."));
      return;
    }

    Serial.print(F("OTA validation failed: "));
    Serial.println(static_cast<int>(err));
    const esp_err_t rollbackErr = esp_ota_mark_app_invalid_rollback_and_reboot();
    Serial.print(F("OTA rollback request result: "));
    Serial.println(static_cast<int>(rollbackErr));
    _awaitingValidation = false;
#else
    (void)now;
#endif
  }

  void handleWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
    if (!_active) {
      return;
    }

    switch (event) {
      case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
        Serial.println(F("OTA WiFi station associated."));
        logApDebug(F("event: station associated"));
        break;

      case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED: {
        const IPAddress assignedIp(info.wifi_ap_staipassigned.ip.addr);
        Serial.print(F("OTA WiFi station IP assigned: "));
        Serial.println(assignedIp);
        logApDebug(F("event: station ip assigned"));
        break;
      }

      case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED:
        Serial.println(F("OTA WiFi station disconnected."));
        logApDebug(F("event: station disconnected"));
        break;

      default:
        break;
    }
  }

  void configureWebServer() {
    if (_webConfigured) {
      return;
    }

    _server.on("/", HTTP_GET, [this]() { serveOtaPage(); });
    _server.on("/favicon.ico", HTTP_GET, [this]() { _server.send(204); });
    _server.on("/update", HTTP_POST, [this]() { handleUpdateFinish(); }, [this]() { handleUpdateUpload(); });
    _server.onNotFound([this]() { serveOtaPage(); });

    _webConfigured = true;
  }

  void beginWebServer() {
    configureWebServer();
    _server.begin();
    _webReady = true;
  }

  void stopWebServer() {
    if (_webReady) {
      _server.stop();
      _webReady = false;
    }
  }

  bool ensureAuthenticated() {
    if (Config::OTA_PASSWORD[0] == '\0') {
      return true;
    }

    if (_server.authenticate(Config::OTA_USERNAME, Config::OTA_PASSWORD)) {
      return true;
    }

    _server.requestAuthentication(BASIC_AUTH, kAuthRealm);
    return false;
  }

  void sendNoCacheHeaders() {
    _server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0");
    _server.sendHeader("Pragma", "no-cache");
    _server.sendHeader("Expires", "-1");
  }

  void serveOtaPage() {
    if (!ensureAuthenticated()) {
      return;
    }

    sendNoCacheHeaders();
    const String authLabel = Config::OTA_PASSWORD[0] == '\0'
      ? String(F("No login required"))
      : String(Config::OTA_USERNAME) + F(" / OTA password");
    OtaPage::serve(_server, String(Config::OTA_SSID), authLabel, Config::OTA_WINDOW_MS / 60000UL);
  }

  void handleUpdateUpload() {
    if (Config::OTA_PASSWORD[0] != '\0' && !_server.authenticate(Config::OTA_USERNAME, Config::OTA_PASSWORD)) {
      _uploadSuccess = false;
      _uploadMessage = F("Authentication failed.");
      return;
    }

    HTTPUpload &upload = _server.upload();
    switch (upload.status) {
      case UPLOAD_FILE_START:
        resetUploadState();
        _deadlineMs = millis() + Config::OTA_WINDOW_MS;
        Serial.print(F("OTA upload started: "));
        Serial.println(upload.filename);
        if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
          failUpload(Update.errorString());
          return;
        }
        _uploadInProgress = true;
        break;

      case UPLOAD_FILE_WRITE:
        if (_uploadInProgress) {
          if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            failUpload(Update.errorString());
            return;
          }
          _uploadBytesReceived += upload.currentSize;
          _deadlineMs = millis() + Config::OTA_WINDOW_MS;
          logUploadProgress();
        }
        break;

      case UPLOAD_FILE_END:
        if (_uploadInProgress) {
          _uploadInProgress = false;
          if (Update.end(true)) {
            _uploadSuccess = true;
            _uploadMessage = F("Update complete. Rebooting...");
          } else {
            failUpload(Update.errorString());
          }
        }
        break;

      case UPLOAD_FILE_ABORTED:
        Update.abort();
        _uploadInProgress = false;
        _uploadSuccess = false;
        _uploadMessage = F("Upload aborted.");
        break;
    }
  }

  void handleUpdateFinish() {
    if (!ensureAuthenticated()) {
      return;
    }

    sendNoCacheHeaders();
    _server.sendHeader("Connection", "close");

    if (_uploadSuccess) {
      _rebootScheduled = true;
      _rebootAtMs = millis() + 1200;
      _deadlineMs = _rebootAtMs + 5000;
      _buzzer.sequence(2);
      Serial.println(F("OTA_SUCCESS"));
      _server.send(200, "text/plain; charset=utf-8", _uploadMessage);
      return;
    }

    const String message = _uploadMessage.length() > 0 ? _uploadMessage : String(F("Update failed."));
    _server.send(500, "text/plain; charset=utf-8", message);
  }

  void failUpload(const String &message) {
    Update.abort();
    _uploadInProgress = false;
    _uploadSuccess = false;
    _uploadMessage = message.length() > 0 ? message : String(F("Update failed."));
  }

  void logUploadProgress() {
    const uint8_t bucket = static_cast<uint8_t>(_uploadBytesReceived / 65536UL);
    if (bucket == _uploadProgressBucket) {
      return;
    }

    _uploadProgressBucket = bucket;
    Serial.print(F("OTA received: "));
    Serial.print(_uploadBytesReceived / 1024UL);
    Serial.println(F(" KB"));
  }

  void resetUploadState() {
    _uploadInProgress = false;
    _uploadSuccess = false;
    _uploadBytesReceived = 0;
    _uploadProgressBucket = 0xFF;
    _uploadMessage = String();
  }

  void signalOtaHeartbeat(uint32_t now) {
    if (now - _lastOtaSignalMs < Config::OTA_SIGNAL_MS) {
      return;
    }

    _lastOtaSignalMs = now;
    _buzzer.sequence(1);
  }

  const __FlashStringHelper *wifiModeName(wifi_mode_t mode) const {
    switch (mode) {
      case WIFI_MODE_NULL: return F("NULL");
      case WIFI_MODE_STA: return F("STA");
      case WIFI_MODE_AP: return F("AP");
      case WIFI_MODE_APSTA: return F("AP+STA");
      default: return F("UNKNOWN");
    }
  }

#if defined(ESP32)
  const __FlashStringHelper *wifiAuthModeName(wifi_auth_mode_t mode) const {
    switch (mode) {
      case WIFI_AUTH_OPEN: return F("OPEN");
      case WIFI_AUTH_WEP: return F("WEP");
      case WIFI_AUTH_WPA_PSK: return F("WPA_PSK");
      case WIFI_AUTH_WPA2_PSK: return F("WPA2_PSK");
      case WIFI_AUTH_WPA_WPA2_PSK: return F("WPA_WPA2_PSK");
      case WIFI_AUTH_WPA2_ENTERPRISE: return F("WPA2_ENTERPRISE");
      case WIFI_AUTH_WPA3_PSK: return F("WPA3_PSK");
      case WIFI_AUTH_WPA2_WPA3_PSK: return F("WPA2_WPA3_PSK");
      case WIFI_AUTH_WAPI_PSK: return F("WAPI_PSK");
      default: return F("AUTH_UNKNOWN");
    }
  }

  const __FlashStringHelper *wifiBandwidthName(wifi_bandwidth_t bandwidth) const {
    switch (bandwidth) {
      case WIFI_BW_HT20: return F("HT20");
      case WIFI_BW_HT40: return F("HT40");
      default: return F("BW_UNKNOWN");
    }
  }
#endif

  void logApDebug(const __FlashStringHelper *stage) {
    Serial.print(F("[OTA AP DEBUG] "));
    Serial.println(stage);

    Serial.print(F("  WiFi.getMode(): "));
    Serial.println(wifiModeName(WiFi.getMode()));
    Serial.print(F("  WiFi.softAPSSID(): "));
    Serial.println(WiFi.softAPSSID());
    Serial.print(F("  WiFi.softAPIP(): "));
    Serial.println(WiFi.softAPIP());
    Serial.print(F("  WiFi.softAP stations: "));
    Serial.println(WiFi.softAPgetStationNum());

#if defined(ESP32)
    wifi_mode_t mode = WIFI_MODE_NULL;
    esp_err_t err = esp_wifi_get_mode(&mode);
    Serial.print(F("  esp_wifi_get_mode(): "));
    if (err == ESP_OK) {
      Serial.println(wifiModeName(mode));
    } else {
      Serial.print(F("err "));
      Serial.println(static_cast<int>(err));
    }

    uint8_t primary = 0;
    wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
    err = esp_wifi_get_channel(&primary, &second);
    Serial.print(F("  esp_wifi_get_channel(): "));
    if (err == ESP_OK) {
      Serial.print(primary);
      Serial.print(F(" second="));
      Serial.println(static_cast<int>(second));
    } else {
      Serial.print(F("err "));
      Serial.println(static_cast<int>(err));
    }

    wifi_config_t apConfig = {};
    err = esp_wifi_get_config(WIFI_IF_AP, &apConfig);
    Serial.print(F("  esp_wifi_get_config(AP): "));
    if (err == ESP_OK) {
      char ssid[33] = {0};
      size_t ssidLen = apConfig.ap.ssid_len;
      if (ssidLen > sizeof(ssid) - 1) {
        ssidLen = sizeof(ssid) - 1;
      }
      memcpy(ssid, apConfig.ap.ssid, ssidLen);
      Serial.print(F("ssid="));
      Serial.print(ssid);
      Serial.print(F(" channel="));
      Serial.print(apConfig.ap.channel);
      Serial.print(F(" hidden="));
      Serial.print(apConfig.ap.ssid_hidden);
      Serial.print(F(" max_conn="));
      Serial.print(apConfig.ap.max_connection);
      Serial.print(F(" auth="));
      Serial.println(wifiAuthModeName(apConfig.ap.authmode));
    } else {
      Serial.print(F("err "));
      Serial.println(static_cast<int>(err));
    }

    wifi_bandwidth_t bandwidth = WIFI_BW_HT20;
    err = esp_wifi_get_bandwidth(WIFI_IF_AP, &bandwidth);
    Serial.print(F("  esp_wifi_get_bandwidth(AP): "));
    if (err == ESP_OK) {
      Serial.println(wifiBandwidthName(bandwidth));
    } else {
      Serial.print(F("err "));
      Serial.println(static_cast<int>(err));
    }

    int8_t txPower = 0;
    err = esp_wifi_get_max_tx_power(&txPower);
    Serial.print(F("  esp_wifi_get_max_tx_power(): "));
    if (err == ESP_OK) {
      Serial.println(static_cast<int>(txPower));
    } else {
      Serial.print(F("err "));
      Serial.println(static_cast<int>(err));
    }
#endif
  }

  bool startWindow(uint32_t now) {
    bool openAp = Config::OTA_AP_PASSWORD[0] == '\0';
    if (!openAp) {
      const size_t length = strlen(Config::OTA_AP_PASSWORD);
      if (length < 8 || length > 63) {
        Serial.print(F("OTA AP password length invalid for WPA2 ("));
        Serial.print(length);
        Serial.println(F("). Starting OPEN AP; OTA web auth remains enabled."));
        openAp = true;
      }
    }

    WiFi.persistent(false);
    WiFi.setSleep(false);
    bool started = false;

    for (uint8_t attempt = 1; attempt <= 3 && !started; ++attempt) {
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_OFF);
      delay(120);
      WiFi.mode(WIFI_AP);
      delay(250);

      Serial.print(F("OTA AP start attempt "));
      Serial.println(attempt);

      started = openAp
        ? WiFi.softAP(Config::OTA_SSID, nullptr, Config::OTA_AP_CHANNEL, 0, Config::OTA_AP_MAX_CONNECTIONS)
        : WiFi.softAP(Config::OTA_SSID, Config::OTA_AP_PASSWORD, Config::OTA_AP_CHANNEL, 0, Config::OTA_AP_MAX_CONNECTIONS);

      if (!started) {
        Serial.println(F("OTA AP start attempt failed."));
      }
    }

    if (!started) {
      logApDebug(F("start failed"));
      WiFi.mode(WIFI_OFF);
      _authorizer.resumeAfterOta();
      _router.setOtaMode(false);
      return false;
    }

#if defined(ESP32)
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
    esp_wifi_set_max_tx_power(Config::OTA_AP_TX_POWER);
#endif

    beginWebServer();
    resetCancelSequence();
    resetUploadState();

    _active = true;
    _deadlineMs = now + Config::OTA_WINDOW_MS;
    _lastStationCount = WiFi.softAPgetStationNum();
    _cancelArmMs = now + Config::OTA_CANCEL_GUARD_MS;
    _lastApDebugMs = now;
    _lastOtaSignalMs = now;

    Serial.println(F("OTA_START"));
    Serial.print(F("OTA web ready: http://"));
    Serial.print(WiFi.softAPIP());
    Serial.println('/');
    logApDebug(F("post-start"));
    return true;
  }

  void stopWindow(const __FlashStringHelper *reason) {
    stopWebServer();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    _authorizer.resumeAfterOta();
    _router.setOtaMode(false);

    resetCancelSequence();
    resetUploadState();
    _active = false;
    _pendingStart = false;
    _unlockPending = false;
    _startPhase = StartPhase::NONE;
    _rebootScheduled = false;
    _rebootAtMs = 0;
    _lastStationCount = 0;
    _lastApDebugMs = 0;
    _deadlineMs = 0;
    _cancelArmMs = 0;
    resetUnlockSequence();

    Serial.print(F("OTA stopped: "));
    Serial.println(reason);
  }

  void timeoutWindow() {
    Serial.println(F("OTA_TIMEOUT"));
    _buzzer.errorDouble();
    stopWindow(F("idle timeout"));
  }

  void cancelWindow() {
    if (_pendingStart) {
      cancelPendingStart(F("OTA cancelled before AP start."));
      _cancelArmMs = 0;
      return;
    }

    if (_active && !_uploadInProgress && !_rebootScheduled) {
      stopWindow(F("user cancel"));
    }
  }

  void resetCancelSequence() {
    _cancelCollecting = false;
    _cancelPressCount = 0;
    _cancelDeadlineMs = 0;
  }

  Router &_router;
  Actuator &_actuator;
  Authorizer &_authorizer;
  Buzzer &_buzzer;
  WebServer _server;

  bool _enabled = false;
  bool _active = false;
  bool _awaitingValidation = false;
  bool _pendingStart = false;
  bool _unlockPending = false;
  bool _cancelCollecting = false;
  bool _webConfigured = false;
  bool _webReady = false;
  bool _uploadInProgress = false;
  bool _uploadSuccess = false;
  bool _rebootScheduled = false;

  StartPhase _startPhase = StartPhase::NONE;
  uint8_t _uploadProgressBucket = 0xFF;
  uint8_t _lastStationCount = 0;
  uint8_t _cancelPressCount = 0;
  uint8_t _unlockAttemptCount = 0;
  uint32_t _bootMs = 0;
  uint32_t _deadlineMs = 0;
  uint32_t _lastApDebugMs = 0;
  uint32_t _lastOtaSignalMs = 0;
  uint32_t _cancelArmMs = 0;
  uint32_t _cancelDeadlineMs = 0;
  uint32_t _rebootAtMs = 0;
  uint32_t _phaseStartedMs = 0;
  uint32_t _unlockRetryAtMs = 0;
  size_t _uploadBytesReceived = 0;
  String _uploadMessage;
};

LockStorage storage;
ButtonSensor buttonSensor;
Buzzer buzzer;
Authorizer authorizer;
Actuator actuator(storage);
Router router(authorizer, actuator, buzzer, storage);
OtaService otaService(router, actuator, authorizer, buzzer);

static bool handleOtaWindowRequest(uint32_t now) {
  return otaService.requestWindow(now);
}

namespace {
#if defined(ESP32)
bool gTaskWdtReady = false;

void resetTaskWdt() {
  if (!gTaskWdtReady) {
    return;
  }

  esp_task_wdt_reset();
}

void initTaskWdt() {
  const esp_task_wdt_config_t config = {
      .timeout_ms = Config::TASK_WDT_TIMEOUT_MS,
      .idle_core_mask = 0,
      .trigger_panic = true,
  };

  esp_err_t err = esp_task_wdt_init(&config);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    Serial.print(F("Task WDT init failed: "));
    Serial.println(static_cast<int>(err));
    return;
  }

  err = esp_task_wdt_add(nullptr);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    Serial.print(F("Task WDT add failed: "));
    Serial.println(static_cast<int>(err));
    return;
  }

  gTaskWdtReady = true;
  esp_task_wdt_reset();
  Serial.print(F("Task WDT ready: "));
  Serial.print(Config::TASK_WDT_TIMEOUT_MS);
  Serial.println(F(" ms"));
}
#else
void resetTaskWdt() {}
void initTaskWdt() {}
#endif
}  // namespace

void setup() {
  pinMode(Config::MOTOR_IN1_PIN, OUTPUT);
  digitalWrite(Config::MOTOR_IN1_PIN, LOW);
  pinMode(Config::MOTOR_IN2_PIN, OUTPUT);
  digitalWrite(Config::MOTOR_IN2_PIN, LOW);

  Serial.begin(115200);
  Serial.println(F("BOOT"));

  buttonSensor.begin();
  buzzer.begin();
  actuator.begin();

  const uint32_t bootSettleStarted = millis();
  while (millis() - bootSettleStarted < 3000) {
    buzzer.update(millis());
  }

  initTaskWdt();
  resetTaskWdt();
  authorizer.begin();
  resetTaskWdt();
  router.setOtaRequestHandler(handleOtaWindowRequest);
  router.begin(millis());
  resetTaskWdt();
  otaService.begin(millis());
  resetTaskWdt();
  buzzer.bootMelody();
  resetTaskWdt();

  Serial.println(F("ESP32-C3 lock firmware ready."));
}

void loop() {
  const uint32_t now = millis();

  if (buttonSensor.read(now)) {
    if (otaService.blocksUserInput()) {
      otaService.handlePress(now);
    } else {
      router.handlePress(now);
    }
  }

  authorizer.update(now);
  actuator.update(now);
  router.update(now);
  otaService.update(now);
  buzzer.update(now);
  resetTaskWdt();
}
