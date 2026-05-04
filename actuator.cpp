#include "actuator.h"

namespace {
struct MotorRampPoint {
  uint16_t elapsedMs;
  uint8_t percent;
};

constexpr MotorRampPoint kMotorRamp[] = {
    {0, 0},
    {20, 25},
    {40, 40},
    {60, 55},
    {80, 70},
    {100, 85},
    {120, 100},
};
}  // namespace

Actuator::Actuator(LockStorage &storage) : _storage(storage) {}

void Actuator::begin() {
  pinMode(kMotorIn1Pin, OUTPUT);
  pinMode(kMotorIn2Pin, OUTPUT);
  pinMode(kLimitClosedPin, INPUT_PULLUP);
  pinMode(kLimitOpenedPin, INPUT_PULLUP);
  analogWriteResolution(kMotorIn1Pin, Config::MOTOR_PWM_RESOLUTION_BITS);
  analogWriteFrequency(kMotorIn1Pin, Config::MOTOR_PWM_FREQUENCY_HZ);
  analogWriteResolution(kMotorIn2Pin, Config::MOTOR_PWM_RESOLUTION_BITS);
  analogWriteFrequency(kMotorIn2Pin, Config::MOTOR_PWM_FREQUENCY_HZ);

  const uint32_t now = millis();
  updateStableLimitStates(now);
  stopMotor();
  pollLimitStateLogging(now);
  restoreStateFromInputs(now);
}

bool Actuator::open(uint32_t now) {
  return moveTo(true, now);
}

bool Actuator::close(uint32_t now) {
  return moveTo(false, now);
}

void Actuator::update(uint32_t now) {
  updateStableLimitStates(now);
  pollLimitStateLogging(now);

  if (!_busy) {
    return;
  }

  const uint32_t elapsed = now - _startedMs;
  updateMotorRamp(now);

  if (elapsed >= Config::LIMIT_IGNORE_START_MS) {
    if (_targetOpen) {
      if (limitOpenedActive(now)) {
        commitMove(true, F("OPEN limit"), elapsed);
        return;
      }
    } else {
      if (limitClosedActive(now)) {
        commitMove(false, F("CLOSED limit"), elapsed);
        return;
      }
    }
  }

  if (elapsed >= Config::ACTUATOR_TIMEOUT_MS) {
    finishTimedOutMove(elapsed);
  }
}

bool Actuator::isBusy() const {
  return _busy;
}

bool Actuator::isMoving() const {
  return _busy;
}

bool Actuator::isOpen() const {
  return _open;
}

void Actuator::restoreStateFromInputs(uint32_t now) {
  const LimitPosition position = readLimitPosition(now);
  if (position == LimitPosition::OPEN) {
    _open = true;
    Serial.println(F("Boot position: OPEN (switch)"));
    return;
  }

  if (position == LimitPosition::CLOSED) {
    _open = false;
    Serial.println(F("Boot position: CLOSED (switch)"));
    return;
  }

  Serial.println(F("SENSOR_ERROR"));
  Serial.println(F("SENSOR_ERROR: limit switches ambiguous on boot. Using flash."));
  if (restoreStateFromStorage(F("Boot position"))) {
    return;
  }

  _open = true;
  Serial.println(F("Boot position: OPEN (default fallback)"));
}

bool Actuator::restoreStateFromStorage(const __FlashStringHelper *prefix) {
  bool storedOpen = true;
  if (!_storage.loadOpenState(storedOpen)) {
    return false;
  }

  _open = storedOpen;
  Serial.print(prefix);
  Serial.println(_open ? F(": OPEN (flash)") : F(": CLOSED (flash)"));
  return true;
}

void Actuator::persistState() {
  if (!_storage.saveOpenState(_open)) {
    Serial.println(F("Lock state persist failed."));
  }
}

bool Actuator::moveTo(bool openState, uint32_t now) {
  if (_busy) {
    return false;
  }

  logCurrentLimitState(F("Limit state before move"), now);
  refreshStateBeforeMotorInteraction(now);
  if (_open == openState) {
    Serial.println(openState ? F("Already OPEN.") : F("Already CLOSED."));
    return true;
  }

  _busy = true;
  _moveStartedOpen = _open;
  _targetOpen = openState;
  _startedMs = now;
  resetDebounce();

  Serial.print(F("Motor start: "));
  Serial.println(openState ? F("OPEN") : F("CLOSE"));

  if (openState) {
    driveOpen();
    Serial.println(F("Actuator opening..."));
  } else {
    driveClose();
    Serial.println(F("Actuator closing..."));
  }

  return true;
}

void Actuator::commitMove(bool openState, const __FlashStringHelper *reason, uint32_t runtimeMs) {
  stopMotor();
  _busy = false;
  _open = openState;
  persistState();

  Serial.print(F("Motor stop: "));
  Serial.print(reason);
  Serial.print(F(" after "));
  Serial.print(runtimeMs);
  Serial.println(F(" ms"));

  Serial.println(_open ? F("Lock state: OPEN.") : F("Lock state: CLOSED."));
  Serial.println(_open ? F("OPEN") : F("CLOSE"));
}

void Actuator::rollbackMove(const __FlashStringHelper *reason, uint32_t runtimeMs, const __FlashStringHelper *detail) {
  stopMotor();
  _busy = false;
  _open = _moveStartedOpen;

  Serial.print(F("Motor stop: "));
  Serial.print(reason);
  Serial.print(F(" after "));
  Serial.print(runtimeMs);
  Serial.println(F(" ms"));

  if (detail != nullptr) {
    Serial.print(F("Move rollback: "));
    Serial.println(detail);
  }

  Serial.println(_open ? F("Lock state rollback: OPEN.") : F("Lock state rollback: CLOSED."));
  Serial.println(_open ? F("OPEN") : F("CLOSE"));
}

void Actuator::finishTimedOutMove(uint32_t runtimeMs) {
  const uint32_t now = millis();
  logCurrentLimitState(F("Limit state on timeout"), now);
  const LimitPosition position = readLimitPosition(now);

  if (position == LimitPosition::OPEN) {
    if (_targetOpen) {
      commitMove(true, F("TIMEOUT resolved by OPEN switch"), runtimeMs);
      return;
    }

    rollbackMove(F("TIMEOUT fallback"), runtimeMs, F("target CLOSE not reached; OPEN switch still active"));
    return;
  }

  if (position == LimitPosition::CLOSED) {
    if (!_targetOpen) {
      commitMove(false, F("TIMEOUT resolved by CLOSED switch"), runtimeMs);
      return;
    }

    rollbackMove(F("TIMEOUT fallback"), runtimeMs, F("target OPEN not reached; CLOSED switch still active"));
    return;
  }

  rollbackMove(F("TIMEOUT fallback"), runtimeMs, F("result unverified; restoring previous committed state"));
}

bool Actuator::limitOpenedActive(uint32_t now) {
  updateStableLimitStates(now);
  return _openLimit.stableLow;
}

bool Actuator::limitClosedActive(uint32_t now) {
  updateStableLimitStates(now);
  return _closedLimit.stableLow;
}

void Actuator::updateStableLimitStates(uint32_t now) {
  updateLimitSignalState(digitalRead(kLimitOpenedPin) == LOW, _openLimit, now);
  updateLimitSignalState(digitalRead(kLimitClosedPin) == LOW, _closedLimit, now);
}

void Actuator::updateLimitSignalState(bool rawLow, LimitSignalState &state, uint32_t now) {
  if (!state.primed) {
    state.primed = true;
    state.rawLow = rawLow;
    state.stableLow = rawLow;
    state.changedMs = now;
    return;
  }

  if (rawLow != state.rawLow) {
    state.rawLow = rawLow;
    state.changedMs = now;
    return;
  }

  if (state.stableLow != state.rawLow && now - state.changedMs >= Config::LIMIT_DEBOUNCE_MS) {
    state.stableLow = state.rawLow;
  }
}

void Actuator::resetDebounce() {
  _openLimit.changedMs = _startedMs;
  _closedLimit.changedMs = _startedMs;
}

Actuator::LimitPosition Actuator::readLimitPosition(uint32_t now) {
  updateStableLimitStates(now);
  const bool closed = _closedLimit.stableLow;
  const bool opened = _openLimit.stableLow;

  return decodeLimitPosition(closed, opened);
}

Actuator::LimitPosition Actuator::decodeLimitPosition(bool closed, bool opened) {
  if (opened && !closed) {
    return LimitPosition::OPEN;
  }

  if (closed && !opened) {
    return LimitPosition::CLOSED;
  }

  return LimitPosition::SENSOR_ERROR;
}

const __FlashStringHelper *Actuator::limitPositionLabel(LimitPosition position) {
  switch (position) {
    case LimitPosition::OPEN:
      return F("OPEN");
    case LimitPosition::CLOSED:
      return F("CLOSED");
    case LimitPosition::SENSOR_ERROR:
    default:
      return F("SENSOR_ERROR");
  }
}

void Actuator::logLimitState(const __FlashStringHelper *prefix, bool closed, bool opened, LimitPosition position) const {
  Serial.print(prefix);
  Serial.print(F(": pin"));
  Serial.print(kLimitOpenedPin);
  Serial.print(F("(open)="));
  Serial.print(opened ? F("LOW") : F("HIGH"));
  Serial.print(F(", pin"));
  Serial.print(kLimitClosedPin);
  Serial.print(F("(closed)="));
  Serial.print(closed ? F("LOW") : F("HIGH"));
  Serial.print(F(", position="));
  Serial.println(limitPositionLabel(position));
}

void Actuator::logCurrentLimitState(const __FlashStringHelper *prefix, uint32_t now) {
  updateStableLimitStates(now);
  const bool closed = _closedLimit.stableLow;
  const bool opened = _openLimit.stableLow;
  const LimitPosition position = decodeLimitPosition(closed, opened);
  logLimitState(prefix, closed, opened, position);
}

void Actuator::pollLimitStateLogging(uint32_t now) {
  updateStableLimitStates(now);
  const bool closed = _closedLimit.stableLow;
  const bool opened = _openLimit.stableLow;
  const LimitPosition position = decodeLimitPosition(closed, opened);

  if (_limitLogPrimed && closed == _lastClosedLogged && opened == _lastOpenedLogged && position == _lastLoggedPosition) {
    return;
  }

  _limitLogPrimed = true;
  _lastClosedLogged = closed;
  _lastOpenedLogged = opened;
  _lastLoggedPosition = position;
  logLimitState(F("Limit state"), closed, opened, position);
}

void Actuator::refreshStateBeforeMotorInteraction(uint32_t now) {
  const LimitPosition position = readLimitPosition(now);
  if (position == LimitPosition::OPEN) {
    _open = true;
    return;
  }

  if (position == LimitPosition::CLOSED) {
    _open = false;
    return;
  }

  Serial.println(F("SENSOR_ERROR"));
  logCurrentLimitState(F("Limit state ambiguous"), now);
  Serial.println(F("SENSOR_ERROR: limit switches ambiguous during motor interaction. Using flash fallback."));
  if (restoreStateFromStorage(F("Motor state fallback"))) {
    return;
  }

  _open = true;
  Serial.println(F("Motor state fallback: OPEN (default)"));
}

void Actuator::updateMotorRamp(uint32_t now) {
  if (!_busy) {
    return;
  }

  applyMotorDuty(dutyForElapsed(now - _startedMs));
}

void Actuator::applyMotorDuty(uint8_t duty) {
  if (_targetOpen) {
    analogWrite(kMotorIn1Pin, duty);
    analogWrite(kMotorIn2Pin, 0);
    return;
  }

  analogWrite(kMotorIn1Pin, 0);
  analogWrite(kMotorIn2Pin, duty);
}

uint8_t Actuator::dutyForElapsed(uint32_t elapsedMs) {
  const size_t lastIndex = (sizeof(kMotorRamp) / sizeof(kMotorRamp[0])) - 1;
  if (elapsedMs >= kMotorRamp[lastIndex].elapsedMs) {
    return Config::MOTOR_PWM_MAX_DUTY;
  }

  for (size_t i = 1; i <= lastIndex; ++i) {
    if (elapsedMs > kMotorRamp[i].elapsedMs) {
      continue;
    }

    const MotorRampPoint &prev = kMotorRamp[i - 1];
    const MotorRampPoint &next = kMotorRamp[i];
    const uint32_t segmentElapsed = elapsedMs - prev.elapsedMs;
    const uint32_t segmentDuration = next.elapsedMs - prev.elapsedMs;
    const uint32_t percent =
        prev.percent + ((segmentElapsed * (next.percent - prev.percent)) + (segmentDuration / 2)) / segmentDuration;
    return static_cast<uint8_t>((percent * Config::MOTOR_PWM_MAX_DUTY + 50) / 100);
  }

  return 0;
}

void Actuator::driveOpen() {
  _targetOpen = true;
  applyMotorDuty(0);
}

void Actuator::driveClose() {
  _targetOpen = false;
  applyMotorDuty(0);
}

void Actuator::stopMotor() {
  analogWrite(kMotorIn1Pin, 0);
  analogWrite(kMotorIn2Pin, 0);
  digitalWrite(kMotorIn1Pin, LOW);
  digitalWrite(kMotorIn2Pin, LOW);
}
