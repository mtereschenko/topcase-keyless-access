#pragma once

#include <Arduino.h>

#include "authorizer.h"
#include "actuator.h"
#include "buzzer.h"
#include "config.h"
#include "storage.h"

class Router {
public:
  using OtaRequestHandler = bool (*)(uint32_t now);

  enum class State {
    BOOT,
    IDLE,
    MOTOR_OPENING,
    MOTOR_CLOSING,
    SHELL_MODE,
    OTA_MODE
  };

  Router(Authorizer &authorizer, Actuator &actuator, Buzzer &buzzer, LockStorage &storage);

  void begin(uint32_t now);
  void update(uint32_t now);
  void handlePress(uint32_t now);

  bool isIdle() const;
  State state() const;

  void setOtaRequestHandler(OtaRequestHandler handler);
  void setOtaMode(bool active);

private:
  enum class AfterCloseAction {
    NONE,
    ENTER_SHELL
  };

  void finalizePresses(uint32_t now);
  void evaluateNormalCommand(uint8_t count, uint32_t now);
  void evaluateShellCommand(uint8_t count, uint32_t now);

  void requestOpen(uint32_t now);
  void requestClose(uint32_t now, bool playTone = true);
  void requestShellMode(uint32_t now);
  void requestOtaWindow(uint32_t now);
  void emergencyOpen(uint32_t now);

  void resetMoveSequence();
  bool launchMoveAttempt(uint32_t now);
  void scheduleMoveRetry(uint32_t now, const __FlashStringHelper *reason);
  void updateMoveRetry(uint32_t now);
  void finishMoveSequenceSuccess(uint32_t now);
  void finishMoveSequenceFailure(uint32_t now);

  void startOpen(uint32_t now, bool playTone = true);
  void startClose(uint32_t now, bool playTone = true);
  void updateMotorState(uint32_t now);
  bool restorePendingClose(uint32_t now);
  void armPendingClose(uint32_t now, const __FlashStringHelper *reason, bool playTone, bool startNow);
  void clearPendingClose(const __FlashStringHelper *reason = nullptr);
  void schedulePendingCloseRetry(uint32_t now, const __FlashStringHelper *reason);
  void updatePendingCloseRetry(uint32_t now);

  void enterShellMode(uint32_t now, bool playTone = true);
  void exitShellMode(uint32_t now);
  void restoreShellMode(uint32_t now);

  void enterIdle(uint32_t now);

  void maybeStartAutoClose(uint32_t now);
  void updateAutoCloseTimer(uint32_t now);
  void processIdleOpenWatchdog(uint32_t now);
  bool isIdleOpenWatchdogEligible(uint32_t now);
  void touchIdleOpenTimer(uint32_t now, const __FlashStringHelper *reason);
  void observeExternalActivity(uint32_t now);
  void syncConnectionSnapshot();

  void setShellPersisted(bool enabled);
  bool loadShellPersisted();

  const __FlashStringHelper *stateName(State state) const;
  void logStatus(uint32_t now);

  Authorizer &_authorizer;
  Actuator &_actuator;
  Buzzer &_buzzer;
  LockStorage &_storage;

  State _state = State::BOOT;
  AfterCloseAction _afterCloseAction = AfterCloseAction::NONE;
  OtaRequestHandler _otaRequestHandler = nullptr;

  bool _collecting = false;
  uint8_t _pressCount = 0;
  uint32_t _collectionDeadlineMs = 0;
  State _collectionContext = State::IDLE;

  bool _lastConnected = false;
  bool _lastObservedConnected = false;
  bool _shellPersisted = false;
  bool _shellEntryPlayTone = true;

  bool _autoCloseArmed = false;
  bool _autoClosePaused = false;
  bool _autoCloseWarned = false;
  bool _pendingClose = false;
  bool _moveSequenceActive = false;
  bool _moveTargetOpen = true;
  bool _moveSuccessTone = true;
  uint32_t _autoCloseStartedMs = 0;
  uint32_t _autoClosePausedMs = 0;
  uint32_t _lastAutoCloseCricketMs = 0;
  uint32_t _pendingCloseNextAttemptMs = 0;
  uint32_t _moveRetryAtMs = 0;
  uint8_t _moveAttemptCount = 0;

  uint32_t _idleOpenLastActivityMs = 0;
  uint32_t _lastStatusLogMs = 0;
};
