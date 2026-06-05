# `sketch_apr16a` Firmware Specification

## 1. Purpose

This firmware drives a motorized top-case lock built around an `ESP32-C3`.

The current design goal is straightforward:

- accept input from one analog press sensor;
- interpret tap counts as commands;
- drive the lock motor until a limit switch confirms the requested position;
- keep retrying close operations when the case should be closed but did not reach the `CLOSED` switch;
- support shell mode and OTA updates;
- expose BLE only as a lightweight presence / connection-status signal.

This is **not** a BLE access-control system anymore.

There is:

- no BLE-based permission check;
- no security setup workflow;
- no peer trust persistence;
- no passkey handling;
- no RSSI hysteresis;
- no stored peer identity.

If the device is running and the user gives `1 tap`, the lock should try to open immediately.

---

## 2. Scope

### In scope

- motor open / close control;
- stable limit-switch interpretation;
- multi-tap command routing;
- persistent storage for lock state, shell mode, and pending-close intent;
- BLE startup, advertising, OTA suspend, OTA resume, and connected / disconnected status;
- OTA web update flow over a local Wi-Fi AP;
- buzzer feedback;
- watchdog protection.

### Out of scope

- BLE security;
- BLE access control;
- distance estimation in meters;
- phone identity persistence;
- mobile app integration;
- cloud or backend connectivity.

---

## 3. Main Entities

### `ButtonSensor` (`main.ino`)

Reads the analog FSR-style input and converts a noisy drifting signal into discrete press events.

Responsibilities:

- boot-time calibration;
- rolling noise sampling;
- adaptive thresholds;
- press / release stability timing;
- stuck-signal rebase for permanently preloaded mechanics.

### `Buzzer` (`buzzer.h`)

Plays non-blocking feedback tones.

Used for:

- tap progress;
- open / close success;
- shell mode on / off;
- retry warning (`three high beeps`);
- auto-close warning;
- cricket reminder;
- error / cancel signals;
- OTA feedback.

### `Actuator` (`actuator.h`, `actuator.cpp`)

Controls the motor and interprets the `OPEN` and `CLOSED` limit switches.

Core rule:

- state is committed only when the target limit switch is confirmed;
- timeout without a confirmed target is not a successful move.

Important details:

- limit switches are debounced in firmware;
- target switch is ignored for the first `80 ms` after a move starts;
- then the target switch must stay stable for `10 ms` to count.

### `Authorizer` (`authorizer.h`)

Despite the legacy name, this is now a minimal BLE presence manager.

Responsibilities:

- initialize BLE;
- advertise a simple presence service;
- track `connected / disconnected`;
- suspend BLE for OTA;
- fully stop the BLE stack for OTA;
- resume BLE after OTA.

It does **not** make access decisions.

### `Router` (`router.h`, `router.cpp`)

The top-level state machine.

Responsibilities:

- count taps;
- map taps to commands;
- start open / close sequences;
- manage shell mode;
- manage auto-close timing;
- manage persistent pending-close retries;
- coordinate OTA entry.

### `OtaService` (`main.ino`)

Owns the OTA update workflow.

Responsibilities:

- verify OTA support;
- stop BLE cleanly;
- bring up Wi-Fi AP;
- serve the embedded OTA page;
- accept firmware upload;
- reopen BLE after OTA exit;
- try to open the lock after OTA AP is already running.

### `LockStorage` (`storage.h`)

Persistent storage wrapper over `Preferences`.

Stored keys:

- `open`
- `shell`
- `pclose`

---

## 4. Hardware Mapping

Current pin mapping from `config.h`:

| Function | Pin |
|---|---:|
| Analog button / FSR input | `GPIO4` |
| Piezo buzzer | `GPIO3` |
| Buzzer return | `GPIO21` |
| Motor IN1 | `GPIO5` |
| Motor IN2 | `GPIO6` |
| OPEN limit switch | `GPIO7` |
| CLOSED limit switch | `GPIO10` |
| Reserved | `GPIO20` |

Important runtime constants:

- Motor PWM: `20 kHz`
- Motor timeout: `800 ms`
- Limit ignore window after move start: `80 ms`
- Limit debounce: `10 ms`
- Move retry delay: `2000 ms`
- Move max attempts per command: `3`
- Pending-close retry delay: `10000 ms`
- Auto-close warning: after `60000 ms`
- Cricket reminder phase: next `60000 ms`, every `5000 ms`

---

## 5. BLE Model

BLE is retained only as a simple presence / stack-alive mechanism.

Current BLE behavior:

- starts on boot;
- advertises a minimal presence service;
- reports whether a phone is currently connected;
- can be suspended and torn down for OTA;
- resumes advertising after OTA.

BLE no longer controls lock access.

Consequences:

- single-tap open is immediate;
- no BLE gate blocks opening;
- no BLE trust or identity is stored;
- no RSSI rule affects routing.

---

## 6. Persistent State Model

### Confirmed lock state

`open` is saved only from actuator commit paths after the requested limit switch is confirmed.

### Shell mode

`shell` persists so shell mode can survive reboot.

### Pending close

`pclose` means the system still intends to get the lock closed.

This is used for:

- auto-close timeout;
- idle-open watchdog close;
- reboot recovery when an automatic close intent existed before reset.

---

## 7. Router States

Current router states:

| State | Meaning |
|---|---|
| `BOOT` | startup / restore |
| `IDLE` | ready for input |
| `MOTOR_OPENING` | open move in progress |
| `MOTOR_CLOSING` | close move in progress |
| `SHELL_MODE` | service mode |
| `OTA_MODE` | OTA flow active |

Removed from the design:

- access wait states;
- security setup mode;
- BLE security states.

---

## 8. Tap Mapping

### Normal mode

| Taps | Behavior |
|---:|---|
| `1` | Open immediately |
| `2` | Close |
| `3` | Enter shell mode |
| `4` | Unused; error tone |
| `5` | Error tone |
| `6-9` | Emergency open |
| `10-20` | Enter OTA window |
| `21+` | Error tone |

### Shell mode

| Taps | Behavior |
|---:|---|
| `3` | Exit shell mode |
| `6-9` | Emergency open |
| `10-20` | Enter OTA window |
| other | Error tone, remain in shell mode |

---

## 9. Move Semantics

### Manual open / close

When the user requests `open` or `close`:

- the request is treated as ground truth;
- the router does not require BLE permission;
- the router starts a move sequence immediately;
- the actuator must confirm the final limit switch;
- if the target limit is not confirmed, the system retries after `2000 ms`;
- after `3` failed attempts, the sequence ends with an error tone.

### Success rule

Open or close is considered successful only when the target limit switch is confirmed.

There is no success commit from:

- BLE state;
- timeout alone;
- stored last-known state alone.

### Retry signal

Between retry attempts the buzzer plays `three high beeps`.

### Failure signal

After the third failed attempt the buzzer plays the error signal.

---

## 10. Auto-Close and Pending-Close Logic

### Auto-close arming

Auto-close is armed when:

- the lock is confirmed open;
- BLE had been connected;
- BLE becomes disconnected;
- the router is not already in an auto-close sequence.

### Auto-close timeline

1. after `60000 ms`: warning tone;
2. during the next `60000 ms`: `cricketTone()` every `5000 ms`;
3. then: arm pending close and start close attempts.

### Idle-open watchdog

If the lock stays open and idle for `300000 ms`, the router arms pending close and starts closing.

### Pending close persistence

If the system still intends to close:

- `pclose` is stored in flash;
- on reboot the router restores that intent;
- if `CLOSED` is not confirmed on boot, it tries closing again.

### Close retries after failure

If a close sequence fails and the lock is still not confirmed closed:

- the close intent remains active;
- another close attempt is scheduled after `10000 ms`.

This continues across reboot until `CLOSED` is actually confirmed or the user explicitly interrupts it by opening.

---

## 11. Shell Mode

Shell mode is a persistent service mode.

Current behavior:

- entered by `3 taps` in normal mode;
- if the lock is open, the router closes first, then enters shell mode;
- exited by `3 taps` in shell mode;
- persisted in storage so reboot can restore it.

---

## 12. OTA Behavior

OTA remains fully supported.

### OTA entry

`10-20 taps` requests OTA mode.

### OTA startup order

Current order is:

1. router enters `OTA_MODE`;
2. BLE is suspended;
3. BLE stack is torn down;
4. wait for BLE settle;
5. start Wi-Fi AP and OTA web server;
6. after AP is up, try to open the lock if needed.

Wi-Fi startup has priority over lock opening.

### OTA unlock behavior

If the lock is not already open:

- OTA starts Wi-Fi first;
- then a retry-based unlock sequence runs;
- OTA remains available even if unlock ultimately fails.

### OTA exit

On timeout or completion:

- Wi-Fi shuts down;
- BLE resumes;
- router leaves `OTA_MODE`.

---

## 13. Status Reporting

Serial status output still reports:

- router state;
- BLE connected yes / no;
- lock state as `open`, `closed`, or `unknown`.

There is no longer any access-control or RSSI field in the status line.

---

## 14. User Stories

### Input and lock control

1. As a user, I want `1 tap` to start opening immediately.
2. As a user, I want `2 taps` to close the lock.
3. As a user, I want `3 taps` to enter shell mode.
4. As a user, I want `3 taps` in shell mode to exit shell mode.
5. As a user, I want `4 taps` to do nothing except clearly signal an error.
6. As a user, I want `6-9 taps` to trigger emergency open.
7. As a user, I want `10-20 taps` to start OTA mode.

### Motion correctness

8. As a user, I want open and close success to depend only on the actual limit switches.
9. As a user, I want the system to ignore noisy limit-switch readings right at motor start.
10. As a user, I want a failed move to retry automatically instead of pretending it worked.
11. As a user, I want the system to stop retrying a manual move after a bounded number of attempts and tell me it failed.

### Auto-close and recovery

12. As a user, I want the case to warn before automatic closing.
13. As a user, I want repeated reminder chirps before automatic closing actually starts.
14. As a user, I want an unfinished automatic close to keep trying again later.
15. As a user, I want that close intent to survive reboot.
16. As a user, I want a manual open command to cancel any pending automatic close intent.

### Shell mode

17. As a user, I want shell mode to survive reboot.
18. As a user, I want shell mode restoration to use the real lock position rather than a blind assumption.

### BLE presence

19. As a user, I want BLE to advertise when the device is running.
20. As a user, I want the firmware to know whether a phone is connected.
21. As a user, I do not want BLE connection state to block opening or closing.

### OTA

22. As a user, I want OTA to remain available even if the lock does not open cleanly.
23. As a user, I want BLE to shut down cleanly before Wi-Fi AP startup.
24. As a user, I want BLE to come back after OTA ends.
25. As a user, I want OTA upload success to reboot into the new firmware and confirm the new image after stable boot.

---

## 15. Explicit Non-Features

These are intentionally absent from the current design:

- BLE permission gating;
- bond persistence;
- identity-based access decisions;
- passkey entry;
- secure setup flow;
- RSSI-based unlock policy;
- reconnect-based access logic.

---

## 16. Source of Truth

This document describes the intended behavior of the current codebase after BLE access-control removal.

If code and this document diverge, the code remains the final source of truth until the next documentation pass.
