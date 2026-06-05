#pragma once

#include <Arduino.h>

#include "config.h"
#include "storage.h"

class Actuator {
public:
  enum class LimitPosition {
    OPEN,
    CLOSED,
    SENSOR_ERROR
  };

  explicit Actuator(LockStorage &storage);

  void begin();
  bool open(uint32_t now);
  bool close(uint32_t now);
  void update(uint32_t now);

  bool isBusy() const;
  bool isMoving() const;
  LimitPosition currentLimitPosition(uint32_t now);
  bool isOpenConfirmed(uint32_t now);
  bool isClosedConfirmed(uint32_t now);

private:

  struct LimitSignalState {
    bool primed = false;
    bool rawLow = false;
    bool stableLow = false;
    uint32_t changedMs = 0;
  };

  static constexpr uint8_t kMotorIn1Pin = Config::MOTOR_IN1_PIN;
  static constexpr uint8_t kMotorIn2Pin = Config::MOTOR_IN2_PIN;
  static constexpr uint8_t kLimitOpenedPin = Config::LIMIT_OPEN_PIN;
  static constexpr uint8_t kLimitClosedPin = Config::LIMIT_CLOSED_PIN;

  void restoreStateFromInputs(uint32_t now);
  bool restoreStateFromStorage(const __FlashStringHelper *prefix = F("State restored"));
  void persistState();

  bool moveTo(bool open, uint32_t now);
  void commitMove(bool openState, const __FlashStringHelper *reason, uint32_t runtimeMs);
  void rollbackMove(const __FlashStringHelper *reason, uint32_t runtimeMs, const __FlashStringHelper *detail = nullptr);
  void finishTimedOutMove(uint32_t runtimeMs);

  void updateStableLimitStates(uint32_t now);
  static void updateLimitSignalState(bool rawLow, LimitSignalState &state, uint32_t now);
  void resetDebounce();

  LimitPosition readLimitPosition(uint32_t now);
  static LimitPosition decodeLimitPosition(bool closed, bool opened);
  static const __FlashStringHelper *limitPositionLabel(LimitPosition position);
  void logLimitState(const __FlashStringHelper *prefix, bool closed, bool opened, LimitPosition position) const;
  void logCurrentLimitState(const __FlashStringHelper *prefix, uint32_t now);
  void pollLimitStateLogging(uint32_t now);
  void updateMotorRamp(uint32_t now);
  void applyMotorDuty(uint8_t duty);
  static uint8_t dutyForElapsed(uint32_t elapsedMs);

  void driveOpen();
  void driveClose();
  void stopMotor();

  LockStorage &_storage;
  bool _busy = false;
  bool _open = true;
  bool _moveStartedOpen = true;
  bool _targetOpen = false;
  uint32_t _startedMs = 0;
  bool _targetLimitTracking = false;
  uint32_t _targetLimitActiveSinceMs = 0;
  LimitSignalState _openLimit;
  LimitSignalState _closedLimit;
  bool _limitLogPrimed = false;
  bool _lastClosedLogged = false;
  bool _lastOpenedLogged = false;
  LimitPosition _lastLoggedPosition = LimitPosition::SENSOR_ERROR;
};
