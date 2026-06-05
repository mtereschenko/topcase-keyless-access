#include "router.h"

Router::Router(Authorizer &authorizer, Actuator &actuator, Buzzer &buzzer, LockStorage &storage)
  : _authorizer(authorizer), _actuator(actuator), _buzzer(buzzer), _storage(storage) {}

void Router::begin(uint32_t now) {
  _state = State::BOOT;
  _lastConnected = _authorizer.isConnected();
  _lastObservedConnected = _lastConnected;
  _pendingClose = false;
  _pendingCloseNextAttemptMs = 0;
  resetMoveSequence();

  if (restorePendingClose(now)) {
    return;
  }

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
    case State::MOTOR_OPENING:
    case State::MOTOR_CLOSING:
      updateMotorState(now);
      break;

    default:
      break;
  }

  updateMoveRetry(now);
  updatePendingCloseRetry(now);
  maybeStartAutoClose(now);
  updateAutoCloseTimer(now);
  processIdleOpenWatchdog(now);
  syncConnectionSnapshot();
  logStatus(now);
}

void Router::handlePress(uint32_t now) {
  touchIdleOpenTimer(now, F("tap"));

  if (_state == State::MOTOR_OPENING || _state == State::MOTOR_CLOSING || _state == State::OTA_MODE) {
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

  if (count == 5 || count == 4) {
    _buzzer.errorDouble();
    enterIdle(now);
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
}

void Router::requestOpen(uint32_t now) {
  touchIdleOpenTimer(now, F("open request"));
  clearPendingClose(F("manual open request"));
  resetMoveSequence();
  startOpen(now);
}

void Router::requestClose(uint32_t now, bool playTone) {
  touchIdleOpenTimer(now, F("close request"));
  _afterCloseAction = AfterCloseAction::NONE;
  resetMoveSequence();
  startClose(now, playTone);
}

void Router::requestShellMode(uint32_t now) {
  touchIdleOpenTimer(now, F("shell on"));
  setShellPersisted(true);
  _shellEntryPlayTone = true;
  resetMoveSequence();

  if (_actuator.isOpenConfirmed(now)) {
    _afterCloseAction = AfterCloseAction::ENTER_SHELL;
    startClose(now, false);
    return;
  }

  enterShellMode(now);
}

void Router::requestOtaWindow(uint32_t now) {
  _autoCloseArmed = false;
  _autoClosePaused = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;
  clearPendingClose(F("ota request"));
  resetMoveSequence();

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
  clearPendingClose(F("emergency open"));
  resetMoveSequence();
  _afterCloseAction = AfterCloseAction::NONE;
  startOpen(now);
}

void Router::resetMoveSequence() {
  _moveSequenceActive = false;
  _moveTargetOpen = true;
  _moveSuccessTone = true;
  _moveRetryAtMs = 0;
  _moveAttemptCount = 0;
}

bool Router::launchMoveAttempt(uint32_t now) {
  if (!_moveSequenceActive || _moveAttemptCount >= Config::MOVE_MAX_ATTEMPTS) {
    return false;
  }

  _moveRetryAtMs = 0;
  _moveAttemptCount++;
  Serial.print(F("MOVE_ATTEMPT "));
  Serial.print(_moveAttemptCount);
  Serial.print(F("/"));
  Serial.print(Config::MOVE_MAX_ATTEMPTS);
  Serial.print(F(": "));
  Serial.println(_moveTargetOpen ? F("OPEN") : F("CLOSE"));

  const bool started = _moveTargetOpen ? _actuator.open(now) : _actuator.close(now);
  if (!started) {
    Serial.println(F("Move attempt failed to start."));
    return false;
  }

  _state = _moveTargetOpen ? State::MOTOR_OPENING : State::MOTOR_CLOSING;
  return true;
}

void Router::scheduleMoveRetry(uint32_t now, const __FlashStringHelper *reason) {
  _moveRetryAtMs = now + Config::MOVE_RETRY_DELAY_MS;
  Serial.print(F("MOVE_RETRY_SCHEDULED in "));
  Serial.print(Config::MOVE_RETRY_DELAY_MS);
  Serial.print(F(" ms"));
  if (reason != nullptr) {
    Serial.print(F(": "));
    Serial.println(reason);
  } else {
    Serial.println();
  }
  _buzzer.retryTripleHigh();
}

void Router::updateMoveRetry(uint32_t now) {
  if (!_moveSequenceActive || _moveRetryAtMs == 0) {
    return;
  }

  if (_state != State::IDLE || _actuator.isBusy()) {
    return;
  }

  const bool targetConfirmed = _moveTargetOpen ? _actuator.isOpenConfirmed(now) : _actuator.isClosedConfirmed(now);
  if (targetConfirmed) {
    finishMoveSequenceSuccess(now);
    return;
  }

  if (now < _moveRetryAtMs) {
    return;
  }

  Serial.println(F("MOVE_RETRY"));
  if (!launchMoveAttempt(now)) {
    finishMoveSequenceFailure(now);
  }
}

void Router::finishMoveSequenceSuccess(uint32_t now) {
  if (!_moveSequenceActive) {
    enterIdle(now);
    return;
  }

  const bool targetOpen = _moveTargetOpen;
  const bool playSuccessTone = _moveSuccessTone;
  const bool enterShellAfterClose = !targetOpen && _afterCloseAction == AfterCloseAction::ENTER_SHELL;

  if (!targetOpen && _pendingClose) {
    clearPendingClose(F("closed limit confirmed"));
  }

  resetMoveSequence();

  if (playSuccessTone) {
    if (targetOpen) {
      _buzzer.openTone();
    } else {
      _buzzer.closeTone();
    }
  }

  if (enterShellAfterClose) {
    enterShellMode(now, _shellEntryPlayTone);
    return;
  }

  enterIdle(now);
}

void Router::finishMoveSequenceFailure(uint32_t now) {
  if (!_moveSequenceActive) {
    enterIdle(now);
    return;
  }

  const bool targetOpen = _moveTargetOpen;
  Serial.print(F("MOVE_FAILED after "));
  Serial.print(_moveAttemptCount);
  Serial.println(F(" attempts"));

  if (!targetOpen && _pendingClose) {
    schedulePendingCloseRetry(now, F("3-attempt close sequence failed"));
  }

  resetMoveSequence();
  _buzzer.errorDouble();
  enterIdle(now);
}

void Router::startOpen(uint32_t now, bool playTone) {
  clearPendingClose(F("open motion"));
  resetMoveSequence();
  _moveSequenceActive = true;
  _moveTargetOpen = true;
  _moveSuccessTone = playTone;

  if (!launchMoveAttempt(now)) {
    resetMoveSequence();
    _buzzer.errorDouble();
    enterIdle(now);
    return;
  }

  _autoCloseArmed = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;
}

void Router::startClose(uint32_t now, bool playTone) {
  resetMoveSequence();
  _moveSequenceActive = true;
  _moveTargetOpen = false;
  _moveSuccessTone = playTone;

  if (!launchMoveAttempt(now)) {
    resetMoveSequence();
    _buzzer.errorDouble();
    enterIdle(now);
    return;
  }

  _autoCloseArmed = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;
}

void Router::updateMotorState(uint32_t now) {
  if (_actuator.isBusy()) {
    return;
  }

  touchIdleOpenTimer(now, F("motor stop"));

  if (_moveSequenceActive) {
    const bool targetConfirmed = _moveTargetOpen ? _actuator.isOpenConfirmed(now) : _actuator.isClosedConfirmed(now);
    if (targetConfirmed) {
      finishMoveSequenceSuccess(now);
      return;
    }

    if (_moveAttemptCount < Config::MOVE_MAX_ATTEMPTS) {
      scheduleMoveRetry(now, F("target limit not confirmed"));
      enterIdle(now);
      return;
    }

    finishMoveSequenceFailure(now);
    return;
  }

  enterIdle(now);
}

bool Router::restorePendingClose(uint32_t now) {
  bool pendingClose = false;
  if (!_storage.loadPendingClose(pendingClose) || !pendingClose) {
    return false;
  }

  resetMoveSequence();
  _pendingClose = true;
  Serial.println(F("Pending close restored from flash."));

  if (_actuator.isClosedConfirmed(now)) {
    clearPendingClose(F("already closed on boot"));
    return false;
  }

  _pendingCloseNextAttemptMs = now;
  startClose(now, false);
  return true;
}

void Router::armPendingClose(uint32_t now,
                             const __FlashStringHelper *reason,
                             bool playTone,
                             bool startNow) {
  _autoCloseArmed = false;
  _autoClosePaused = false;
  _autoCloseWarned = false;
  _lastAutoCloseCricketMs = 0;

  if (!_pendingClose) {
    _pendingClose = true;
    if (!_storage.savePendingClose(true)) {
      Serial.println(F("Pending close persist failed."));
    }
  }

  if (_actuator.isClosedConfirmed(now)) {
    clearPendingClose(F("already closed"));
    return;
  }

  Serial.print(F("Pending close armed"));
  if (reason != nullptr) {
    Serial.print(F(": "));
    Serial.println(reason);
  } else {
    Serial.println();
  }

  _pendingCloseNextAttemptMs = startNow ? now : now + Config::PENDING_CLOSE_RETRY_MS;
  if (startNow) {
    startClose(now, playTone);
  }
}

void Router::clearPendingClose(const __FlashStringHelper *reason) {
  if (!_pendingClose) {
    return;
  }

  _pendingClose = false;
  _pendingCloseNextAttemptMs = 0;
  if (!_storage.savePendingClose(false)) {
    Serial.println(F("Pending close clear failed."));
  }

  Serial.print(F("Pending close cleared"));
  if (reason != nullptr) {
    Serial.print(F(": "));
    Serial.println(reason);
  } else {
    Serial.println();
  }
}

void Router::schedulePendingCloseRetry(uint32_t now, const __FlashStringHelper *reason) {
  if (!_pendingClose) {
    return;
  }

  _pendingCloseNextAttemptMs = now + Config::PENDING_CLOSE_RETRY_MS;
  Serial.print(F("Pending close retry scheduled in "));
  Serial.print(Config::PENDING_CLOSE_RETRY_MS);
  Serial.print(F(" ms"));
  if (reason != nullptr) {
    Serial.print(F(": "));
    Serial.println(reason);
  } else {
    Serial.println();
  }
}

void Router::updatePendingCloseRetry(uint32_t now) {
  if (!_pendingClose) {
    return;
  }

  if (_moveSequenceActive && !_moveTargetOpen) {
    return;
  }

  if (_state != State::IDLE || _actuator.isBusy()) {
    return;
  }

  if (_actuator.isClosedConfirmed(now)) {
    clearPendingClose(F("closed while waiting"));
    return;
  }

  if (now < _pendingCloseNextAttemptMs) {
    return;
  }

  Serial.println(F("Pending close retry attempt."));
  startClose(now, false);
}

void Router::enterShellMode(uint32_t now, bool playTone) {
  setShellPersisted(true);
  _afterCloseAction = AfterCloseAction::NONE;
  _state = State::SHELL_MODE;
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
  if (_actuator.isOpenConfirmed(now)) {
    _shellEntryPlayTone = false;
    _afterCloseAction = AfterCloseAction::ENTER_SHELL;
    startClose(now, false);
    return;
  }

  enterShellMode(now, false);
}

void Router::enterIdle(uint32_t now) {
  _state = State::IDLE;
  if (!_moveSequenceActive) {
    _afterCloseAction = AfterCloseAction::NONE;
  }
  _collecting = false;

  if (isIdleOpenWatchdogEligible(now)) {
    touchIdleOpenTimer(now, F("open idle"));
  }
}

void Router::maybeStartAutoClose(uint32_t now) {
  if (_moveSequenceActive) {
    _lastConnected = _authorizer.isConnected();
    return;
  }

  const bool connected = _authorizer.isConnected();

  if (_state != State::IDLE) {
    _lastConnected = connected;
    return;
  }

  if (_actuator.isOpenConfirmed(now) && _lastConnected && !connected && !_autoCloseArmed) {
    _autoCloseArmed = true;
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    _autoCloseStartedMs = now;
    Serial.println(F("Auto-close armed."));
  }

  if (connected && _autoCloseArmed) {
    _autoCloseArmed = false;
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    Serial.println(F("Auto-close cancelled."));
  }

  _lastConnected = connected;
}

void Router::updateAutoCloseTimer(uint32_t now) {
  if (!_autoCloseArmed) {
    _autoClosePaused = false;
    _autoCloseWarned = false;
    _lastAutoCloseCricketMs = 0;
    return;
  }

  if (_actuator.isClosedConfirmed(now) || _authorizer.isConnected()) {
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
    Serial.println(F("AUTO_CLOSE"));
    armPendingClose(now, F("auto-close timeout"), true, true);
  }
}

void Router::processIdleOpenWatchdog(uint32_t now) {
  if (_moveSequenceActive) {
    return;
  }

  if (!isIdleOpenWatchdogEligible(now)) {
    return;
  }

  if (now - _idleOpenLastActivityMs < Config::IDLE_OPEN_TIMEOUT_MS) {
    return;
  }

  Serial.println(F("WATCHDOG_CLOSE"));
  Serial.println(F("IDLE_OPEN_TIMEOUT_CLOSE"));
  armPendingClose(now, F("idle-open watchdog"), false, true);
}

bool Router::isIdleOpenWatchdogEligible(uint32_t now) {
  return _actuator.isOpenConfirmed(now)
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
  const bool connected = _authorizer.isConnected();

  if (connected != _lastObservedConnected) {
    touchIdleOpenTimer(now, connected ? F("ble connect") : F("ble disconnect"));
    _lastObservedConnected = connected;
  }
}

void Router::syncConnectionSnapshot() {
  _lastConnected = _authorizer.isConnected();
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
    case State::OTA_MODE: return F("OTA_MODE");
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
  Serial.print(F(" connected="));
  Serial.print(_authorizer.isConnected() ? F("yes") : F("no"));
  Serial.print(F(" lock="));
  switch (_actuator.currentLimitPosition(now)) {
    case Actuator::LimitPosition::OPEN:
      Serial.println(F("open"));
      break;
    case Actuator::LimitPosition::CLOSED:
      Serial.println(F("closed"));
      break;
    case Actuator::LimitPosition::SENSOR_ERROR:
    default:
      Serial.println(F("unknown"));
      break;
  }
}
