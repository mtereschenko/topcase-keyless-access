#include "router.h"

Router::Router(Authorizer &authorizer, Actuator &actuator, Buzzer &buzzer, LockStorage &storage)
  : _authorizer(authorizer), _actuator(actuator), _buzzer(buzzer), _storage(storage) {}

void Router::begin(uint32_t now) {
  _state = State::BOOT;
  _stateStartedMs = now;
  _lastAuthorized = _authorizer.isAuthorized();
  _lastObservedAuthorized = _lastAuthorized;
  _lastObservedConnected = _authorizer.isConnected();

  _shellPersisted = loadShellPersisted();
  if (_shellPersisted) {
    restoreShellMode(now);
    return;
  }

  enterIdle(now);
}

void Router::update(uint32_t now) {
  observeExternalActivity(now);

  if (_collecting && now >= _collectionDeadlineMs) {
    finalizePresses(now);
  }

  switch (_state) {
    case State::PAIRING_MODE:
      updatePairingMode(now);
      break;

    case State::MOTOR_OPENING:
    case State::MOTOR_CLOSING:
      updateMotorState(now);
      break;

    case State::BUSY:
      updateBusy(now);
      break;

    default:
      break;
  }

  maybeStartAutoClose(now);
  updateAutoCloseTimer(now);
  processIdleOpenWatchdog(now);
  syncAuthorizationSnapshot();
  logStatus(now);
}

void Router::handlePress(uint32_t now) {
  touchIdleOpenTimer(now, F("tap"));

  if (_state == State::BUSY || _state == State::MOTOR_OPENING || _state == State::MOTOR_CLOSING || _state == State::OTA_MODE) {
    return;
  }

  _buzzer.shortBeep();

  if (!_collecting) {
    _collecting = true;
    _pressCount = 0;
    _collectionContext = _state;
    _collectionDeadlineMs = now + Config::MULTI_PRESS_WINDOW_MS;
  }

  _pressCount++;
  _collectionDeadlineMs = now + Config::MULTI_PRESS_WINDOW_MS;
}

bool Router::isIdle() const {
  return _state == State::IDLE;
}

Router::State Router::state() const {
  return _state;
}

void Router::setOtaRequestHandler(OtaRequestHandler handler) {
  _otaRequestHandler = handler;
}

void Router::setOtaMode(bool active) {
  const uint32_t now = millis();
  _autoCloseArmed = false;
  _autoClosePaused = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;
  touchIdleOpenTimer(now, active ? F("enter ota") : F("exit ota"));

  if (active) {
    _state = State::OTA_MODE;
    _stateStartedMs = now;
    return;
  }

  if (_state == State::OTA_MODE) {
    enterIdle(now);
  }
}

void Router::finalizePresses(uint32_t now) {
  const uint8_t count = _pressCount;
  const State context = _collectionContext;

  _collecting = false;
  _pressCount = 0;

  if (context == State::PAIRING_MODE) {
    evaluatePairingCommand(count, now);
    return;
  }

  if (context == State::SHELL_MODE) {
    evaluateShellCommand(count, now);
    return;
  }

  evaluateNormalCommand(count, now);
}

void Router::evaluateNormalCommand(uint8_t count, uint32_t now) {
  if (count >= 21) {
    _buzzer.errorDouble();
    enterIdle(now);
    return;
  }

  if (count >= 10) {
    requestOtaWindow(now);
    return;
  }

  if (count >= 6) {
    emergencyOpen(now);
    return;
  }

  if (count == 5) {
    _buzzer.errorDouble();
    enterIdle(now);
    return;
  }

  if (count == 4) {
    requestPairing(now);
    return;
  }

  if (count == 3) {
    requestShellMode(now);
    return;
  }

  if (count == 2) {
    requestClose(now);
    return;
  }

  if (count == 1) {
    requestOpen(now);
    return;
  }

  _buzzer.errorDouble();
  enterIdle(now);
}

void Router::evaluateShellCommand(uint8_t count, uint32_t now) {
  if (count == 3) {
    exitShellMode(now);
    return;
  }

  if (count >= 6 && count <= 9) {
    setShellPersisted(false);
    emergencyOpen(now);
    return;
  }

  if (count >= 10 && count <= 20) {
    setShellPersisted(false);
    requestOtaWindow(now);
    return;
  }

  _buzzer.errorDouble();
  _state = State::SHELL_MODE;
  _stateStartedMs = now;
}

void Router::evaluatePairingCommand(uint8_t count, uint32_t now) {
  if (count >= 2) {
    _authorizer.stopPairing();
    touchIdleOpenTimer(now, F("exit pairing"));
    _buzzer.longBeep();
    enterIdle(now);
    return;
  }

  _buzzer.errorDouble();
  _state = State::PAIRING_MODE;
}

void Router::requestOpen(uint32_t now) {
  touchIdleOpenTimer(now, F("open request"));

  if (_authorizer.isAuthorized()) {
    startOpen(now);
    return;
  }

  _state = State::BUSY;
  _busyReason = BusyReason::WAIT_AUTH_OPEN;
  _busyStartedMs = now;
}

void Router::requestClose(uint32_t now, bool playTone) {
  touchIdleOpenTimer(now, F("close request"));
  _afterCloseAction = AfterCloseAction::NONE;
  startClose(now, playTone);
}

void Router::requestShellMode(uint32_t now) {
  touchIdleOpenTimer(now, F("shell on"));
  setShellPersisted(true);
  _shellEntryPlayTone = true;

  if (_actuator.isOpen()) {
    _afterCloseAction = AfterCloseAction::ENTER_SHELL;
    startClose(now);
    return;
  }

  enterShellMode(now);
}

void Router::requestPairing(uint32_t now) {
  enterPairingMode(now);
}

void Router::requestOtaWindow(uint32_t now) {
  _autoCloseArmed = false;
  _autoClosePaused = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;

  if (_otaRequestHandler != nullptr && _otaRequestHandler(now)) {
    _buzzer.sequence(3);
    return;
  }

  _buzzer.errorDouble();
  if (_state != State::SHELL_MODE) {
    enterIdle(now);
  }
}

void Router::emergencyOpen(uint32_t now) {
  touchIdleOpenTimer(now, F("emergency open"));
  _afterCloseAction = AfterCloseAction::NONE;
  startOpen(now);
}

void Router::startOpen(uint32_t now, bool playTone) {
  if (!_actuator.open(now)) {
    _buzzer.errorDouble();
    enterIdle(now);
    return;
  }

  _autoCloseArmed = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;
  if (playTone) {
    _buzzer.openTone();
  }

  if (!_actuator.isBusy()) {
    enterIdle(now);
    return;
  }

  _state = State::MOTOR_OPENING;
  _stateStartedMs = now;
}

void Router::startClose(uint32_t now, bool playTone) {
  if (!_actuator.close(now)) {
    _buzzer.errorDouble();
    enterIdle(now);
    return;
  }

  _autoCloseArmed = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;
  if (playTone) {
    _buzzer.closeTone();
  }

  if (!_actuator.isBusy()) {
    if (_afterCloseAction == AfterCloseAction::ENTER_SHELL) {
      enterShellMode(now, _shellEntryPlayTone);
      return;
    }
    enterIdle(now);
    return;
  }

  _state = State::MOTOR_CLOSING;
  _stateStartedMs = now;
}

void Router::updateMotorState(uint32_t now) {
  if (_actuator.isBusy()) {
    return;
  }

  touchIdleOpenTimer(now, F("motor stop"));

  if (_state == State::MOTOR_CLOSING && _afterCloseAction == AfterCloseAction::ENTER_SHELL) {
    enterShellMode(now, _shellEntryPlayTone);
    return;
  }

  enterIdle(now);
}

void Router::updateBusy(uint32_t now) {
  if (_busyReason != BusyReason::WAIT_AUTH_OPEN) {
    enterIdle(now);
    return;
  }

  if (_authorizer.isAuthorized()) {
    startOpen(now);
    return;
  }

  if (now - _busyStartedMs >= Config::AUTH_WAIT_TIMEOUT_MS) {
    Serial.println(F("AUTH_WAIT_TIMEOUT_CLOSE"));
    requestClose(now);
  }
}

void Router::enterShellMode(uint32_t now, bool playTone) {
  setShellPersisted(true);
  _afterCloseAction = AfterCloseAction::NONE;
  _state = State::SHELL_MODE;
  _stateStartedMs = now;
  if (playTone) {
    _buzzer.armedTone();
  }
  Serial.println(F("SHELL_ON"));
}

void Router::exitShellMode(uint32_t now) {
  touchIdleOpenTimer(now, F("shell off"));
  setShellPersisted(false);
  _buzzer.disarmTone();
  Serial.println(F("SHELL_OFF"));
  enterIdle(now);
}

void Router::restoreShellMode(uint32_t now) {
  if (_actuator.isOpen()) {
    _shellEntryPlayTone = false;
    _afterCloseAction = AfterCloseAction::ENTER_SHELL;
    startClose(now, false);
    return;
  }

  enterShellMode(now, false);
}

void Router::enterPairingMode(uint32_t now) {
  touchIdleOpenTimer(now, F("enter pairing"));

  if (!_authorizer.startPairing()) {
    _buzzer.errorDouble();
    enterIdle(now);
    return;
  }

  _autoCloseArmed = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;
  _pairingStartedMs = now;
  _lastPairingSignalMs = now;
  _state = State::PAIRING_MODE;
  _stateStartedMs = now;
  _buzzer.sequence(3);
  Serial.println(F("PAIRING_START"));
}

void Router::updatePairingMode(uint32_t now) {
  if (now - _pairingStartedMs >= Config::PAIRING_TIMEOUT_MS) {
    timeoutPairing(now);
    return;
  }

  if (_authorizer.isConnected() && _authorizer.isBonded()) {
    finishPairingSuccess(now);
    return;
  }

  signalPairingHeartbeat(now);
}

void Router::finishPairingSuccess(uint32_t now) {
  _authorizer.stopPairing();
  touchIdleOpenTimer(now, F("pairing success"));
  _buzzer.sequence(2);
  Serial.println(F("PAIRING_OK"));
  enterIdle(now);
}

void Router::timeoutPairing(uint32_t now) {
  _authorizer.stopPairing();
  touchIdleOpenTimer(now, F("pairing timeout"));
  _buzzer.errorDouble();
  Serial.println(F("PAIRING_TIMEOUT"));
  enterIdle(now);
}

void Router::signalPairingHeartbeat(uint32_t now) {
  if (now - _lastPairingSignalMs < Config::PAIRING_SIGNAL_MS) {
    return;
  }

  _lastPairingSignalMs = now;
  _buzzer.sequence(1);
}

void Router::enterIdle(uint32_t now) {
  _state = State::IDLE;
  _stateStartedMs = now;
  _busyReason = BusyReason::NONE;
  _afterCloseAction = AfterCloseAction::NONE;
  _collecting = false;

  if (isIdleOpenWatchdogEligible()) {
    touchIdleOpenTimer(now, F("open idle"));
  }
}

void Router::maybeStartAutoClose(uint32_t now) {
  const bool authorized = _authorizer.isAuthorized();

  if (_state != State::IDLE) {
    _lastAuthorized = authorized;
    return;
  }

  if (_actuator.isOpen() && _lastAuthorized && !authorized && !_autoCloseArmed) {
    _autoCloseArmed = true;
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    _autoCloseStartedMs = now;
    _authorizer.requestReconnectAdvertising();
    Serial.println(F("Auto-close armed."));
  }

  if (authorized && _autoCloseArmed) {
    _autoCloseArmed = false;
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    Serial.println(F("Auto-close cancelled."));
  }

  _lastAuthorized = authorized;
}

void Router::updateAutoCloseTimer(uint32_t now) {
  if (!_autoCloseArmed) {
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    return;
  }

  if (!_actuator.isOpen()) {
    _autoCloseArmed = false;
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    return;
  }

  if (_authorizer.isAuthorized()) {
    _autoCloseArmed = false;
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    return;
  }

  if (_state != State::IDLE || _actuator.isBusy()) {
    if (!_autoClosePaused) {
      _autoClosePaused = true;
      _autoClosePausedMs = now;
    }
    return;
  }

  if (_autoClosePaused) {
    _autoCloseStartedMs += now - _autoClosePausedMs;
    _autoClosePaused = false;
  }

  const uint32_t elapsedMs = now - _autoCloseStartedMs;

  if (!_autoCloseWarned && elapsedMs >= Config::AUTO_CLOSE_DELAY_MS) {
    _autoCloseWarned = true;
    _lastAutoCloseCricketMs = elapsedMs;
    Serial.println(F("AUTO_CLOSE_WARNING"));
    _buzzer.autoCloseWarningTone();
  }

  if (_autoCloseWarned
      && elapsedMs < Config::AUTO_CLOSE_DELAY_MS + Config::AUTO_CLOSE_WARNING_TO_CLOSE_MS
      && elapsedMs - _lastAutoCloseCricketMs >= Config::AUTO_CLOSE_CRICKET_MS) {
    _lastAutoCloseCricketMs = elapsedMs;
    Serial.println(F("AUTO_CLOSE_CRICKET"));
    _buzzer.cricketTone();
  }

  if (_autoCloseWarned
      && elapsedMs >= Config::AUTO_CLOSE_DELAY_MS + Config::AUTO_CLOSE_WARNING_TO_CLOSE_MS) {
    _autoCloseArmed = false;
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    Serial.println(F("AUTO_CLOSE"));
    requestClose(now);
  }
}

void Router::processIdleOpenWatchdog(uint32_t now) {
  if (!isIdleOpenWatchdogEligible()) {
    return;
  }

  if (now - _idleOpenLastActivityMs < Config::IDLE_OPEN_TIMEOUT_MS) {
    return;
  }

  Serial.println(F("WATCHDOG_CLOSE"));
  Serial.println(F("IDLE_OPEN_TIMEOUT_CLOSE"));
  requestClose(now, false);
}

bool Router::isIdleOpenWatchdogEligible() const {
  return _actuator.isOpen()
      && _state == State::IDLE
      && !_actuator.isMoving();
}

void Router::touchIdleOpenTimer(uint32_t now, const __FlashStringHelper *reason) {
  _idleOpenLastActivityMs = now;
  Serial.print(F("IDLE_OPEN_TIMER_RESET"));
  if (reason != nullptr) {
    Serial.print(F(": "));
    Serial.println(reason);
  } else {
    Serial.println();
  }
}

void Router::observeExternalActivity(uint32_t now) {
  const bool authorized = _authorizer.isAuthorized();
  const bool connected = _authorizer.isConnected();

  if (authorized != _lastObservedAuthorized) {
    touchIdleOpenTimer(now, authorized ? F("ble authorized") : F("ble lost"));
    _lastObservedAuthorized = authorized;
  }

  if (connected != _lastObservedConnected) {
    touchIdleOpenTimer(now, connected ? F("ble reconnect") : F("ble disconnect"));
    _lastObservedConnected = connected;
  }
}

void Router::syncAuthorizationSnapshot() {
  _lastAuthorized = _authorizer.isAuthorized();
}

void Router::setShellPersisted(bool enabled) {
  if (_shellPersisted == enabled) {
    return;
  }

  _shellPersisted = enabled;
  if (!_storage.saveShellMode(enabled)) {
    Serial.println(F("Shell state persist failed."));
  }
}

bool Router::loadShellPersisted() {
  bool persisted = false;
  if (_storage.loadShellMode(persisted)) {
    return persisted;
  }
  return false;
}

const __FlashStringHelper *Router::stateName(State state) const {
  switch (state) {
    case State::BOOT: return F("BOOT");
    case State::IDLE: return F("IDLE");
    case State::MOTOR_OPENING: return F("MOTOR_OPENING");
    case State::MOTOR_CLOSING: return F("MOTOR_CLOSING");
    case State::SHELL_MODE: return F("SHELL_MODE");
    case State::PAIRING_MODE: return F("PAIRING_MODE");
    case State::OTA_MODE: return F("OTA_MODE");
    case State::BUSY: return F("BUSY");
  }
  return F("UNKNOWN");
}

void Router::logStatus(uint32_t now) {
  if (now - _lastStatusLogMs < Config::STATUS_LOG_MS) {
    return;
  }

  _lastStatusLogMs = now;
  Serial.print(F("state="));
  Serial.print(stateName(_state));
  Serial.print(F(" authorized="));
  Serial.print(_authorizer.isAuthorized() ? F("yes") : F("no"));
  Serial.print(F(" connected="));
  Serial.print(_authorizer.isConnected() ? F("yes") : F("no"));
  Serial.print(F(" rssi="));
  Serial.print(_authorizer.getRSSI());
  Serial.print(F(" lock="));
  Serial.println(_actuator.isOpen() ? F("open") : F("closed"));
}
