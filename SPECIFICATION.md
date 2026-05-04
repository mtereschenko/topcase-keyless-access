# `sketch_apr16a` Project Specification

## 1. Document Status

This document describes the **actual current firmware behavior as implemented in code**, not just the original intent.
If code and expectations diverge, this document treats the current implementation as the source of truth.

Primary source files:

- `main.ino`
- `router.h` / `router.cpp`
- `actuator.h` / `actuator.cpp`
- `authorizer.h`
- `buzzer.h`
- `storage.h`
- `config.h`
- `ota_page.h`

---

## 2. Project Goal

This project implements firmware for a motorized lock/top-case controller based on `ESP32-C3`.

The system is expected to:

- accept user input from an analog press sensor;
- decide whether opening is allowed based on BLE proximity/authorization;
- control a motorized open/close actuator with end-stop switches;
- persist the confirmed lock state in flash;
- support service modes such as `shell mode`, pairing, and OTA;
- protect the device from hangs and from falsely committing the lock position.

In short, this is a **BLE-authorized lock/top-case controller with multi-tap button input, auto-close logic, and OTA update support**.

---

## 3. Scope of Responsibility

### 3.1 What the system does

- opens and closes the lock;
- tracks position using two limit switches;
- decides authorization state from BLE status;
- interprets multi-tap user commands;
- performs OTA updates through its own Wi-Fi AP and embedded web page;
- produces audible feedback for states and actions;
- survives reboot while restoring the last confirmed lock state.

### 3.2 What the system does not do

- it does not measure exact physical distance to the phone in meters;
- it does not use a dedicated mobile app or a custom high-level BLE protocol;
- it does not store an event history;
- it does not guarantee absolute correctness with noisy sensors without hardware filtering;
- it does not use cloud services, the internet, or an external backend.

---

## 4. Hardware Configuration

Current pin mapping from `config.h`:

| Function | Pin |
|---|---:|
| Button / FSR analog input | `GPIO4` |
| Piezo buzzer | `GPIO3` |
| Buzzer return | `GPIO21` |
| Motor IN1 | `GPIO5` |
| Motor IN2 | `GPIO6` |
| OPEN limit switch | `GPIO7` |
| CLOSED limit switch | `GPIO10` |
| Reserved | `GPIO20` |

Key hardware-related parameters:

- Motor PWM: `20 kHz`, `8 bit`
- Motor ramp duration: `120 ms`
- Motor move timeout: `800 ms`
- A limit switch state is only accepted after it stays stable for `10 ms`
- Limit switches are ignored for the first `80 ms` after motor start

---

## 5. External Interfaces

### 5.1 User input

- one analog press sensor (`FSR`) that is converted into discrete press events;
- the button logic is adaptive and uses calibration, a rolling noise window, thresholds, and rebase behavior.

### 5.2 Outputs

- open/close motor control;
- piezo buzzer with non-blocking melodies;
- `Serial` logging.

### 5.3 BLE

- the device exposes itself as a BLE HID gamepad;
- supports bonding and pairing;
- authorization depends on bond state and RSSI hysteresis;
- BLE also acts as a rough phone proximity signal.

### 5.4 Wi-Fi / OTA

- entering OTA mode starts a dedicated Wi-Fi access point;
- the OTA web UI is embedded in firmware and does not depend on `LittleFS`;
- firmware upload is handled through HTTP POST `/update`.

### 5.5 Persistent storage

The following values are stored in `Preferences`:

- confirmed lock state `open/closed`;
- persisted `shell mode` flag;
- last bonded peer ID.

---

## 6. Main Entities in the Project

### 6.1 `ButtonSensor` (`main.ino`)

Purpose:

- reads the analog button input;
- filters the signal;
- estimates noise;
- emits discrete press events for the router.

Responsibilities:

- starts calibration after boot;
- keeps a rolling noise window;
- applies separate press and release thresholds;
- requires a minimum stable time for press and release;
- can `rebase` if the sensor stays effectively pressed under permanent preload.

Limitation:

- behavior strongly depends on FSR mechanics and outdoor conditions.

### 6.2 `Buzzer` (`buzzer.h`)

Purpose:

- non-blocking playback of short note sequences.

Supported signals include:

- boot melody;
- short beep for tap feedback;
- cancel and error signals;
- open and close tones;
- shell on/off tones;
- pairing heartbeat;
- cricket tone;
- auto-close warning tone.

### 6.3 `Actuator` (`actuator.h`, `actuator.cpp`)

Purpose:

- drives the lock motor;
- reads limit switches;
- confirms final lock position;
- writes confirmed state to persistent storage.

Core principle:

- movement is handled as a **transaction**:
  - start;
  - movement attempt;
  - result verification using limit switches;
  - `commit` only if the result is confirmed;
  - `rollback` if the result is not confirmed.

Important behavior:

- limit switches are interpreted through **stable** states, not raw instantaneous levels;
- motor stops on confirmed target limit or on timeout;
- timeout handling **does not write a false state** to flash.

### 6.4 `Authorizer` (`authorizer.h`)

Purpose:

- BLE initialization;
- pairing and bonding;
- BLE connection maintenance;
- RSSI measurement;
- deciding whether the owner is authorized.

Responsibilities:

- starts a BLE HID device;
- restores and saves last bonded peer ID;
- starts pairing on demand;
- sends a periodic HID drift report to keep the BLE link active;
- polls RSSI;
- applies RSSI hysteresis:
  - authorize at `RSSI >= -65 dBm`
  - deauthorize at `RSSI < -75 dBm`
- keeps a disconnect grace period of `4 s`.

### 6.5 `Router` (`router.h`, `router.cpp`)

Purpose:

- the top-level state machine for the entire device.

Responsible for:

- interpreting tap counts;
- starting motor actions;
- state transitions;
- shell mode;
- pairing mode;
- busy/wait-for-authorization flow;
- auto-close;
- idle-open watchdog;
- OTA integration.

### 6.6 `OtaService` (`main.ino`)

Purpose:

- full OTA update lifecycle management.

Responsibilities:

- checks whether the current partition scheme supports rollback OTA;
- requests lock opening before OTA;
- suspends BLE;
- deinitializes BLE stack;
- starts Wi-Fi AP;
- serves OTA page and firmware upload;
- supports OTA cancellation by button;
- confirms the new firmware after a stable boot.

### 6.7 `LockStorage` (`storage.h`)

Purpose:

- wrapper around `Preferences` for persistent state storage.

Keys:

- `open`
- `shell`
- `peer`

### 6.8 `OtaPage` (`ota_page.h`)

Purpose:

- embedded HTML/CSS/JS for the OTA page.

Key property:

- the page is fully embedded in firmware;
- it does not depend on a filesystem on the device.

---

## 7. Main System States

### 7.1 `Router` states

| State | Meaning |
|---|---|
| `BOOT` | device startup |
| `IDLE` | main waiting state |
| `MOTOR_OPENING` | lock is opening |
| `MOTOR_CLOSING` | lock is closing |
| `SHELL_MODE` | service/armed mode |
| `PAIRING_MODE` | BLE pairing mode |
| `OTA_MODE` | OTA mode |
| `BUSY` | intermediate logic state, mostly waiting for authorization |

### 7.2 Simplified state transition view

```mermaid
stateDiagram-v2
  [*] --> BOOT
  BOOT --> IDLE
  BOOT --> SHELL_MODE : shell persisted + lock closed
  BOOT --> MOTOR_CLOSING : shell persisted + lock open

  IDLE --> MOTOR_OPENING : 1 tap + authorized
  IDLE --> BUSY : 1 tap + unauthorized
  BUSY --> MOTOR_OPENING : auth granted
  BUSY --> MOTOR_CLOSING : auth timeout

  IDLE --> MOTOR_CLOSING : 2 taps / auto-close / watchdog
  IDLE --> PAIRING_MODE : 4 taps
  IDLE --> OTA_MODE : OTA request accepted

  IDLE --> MOTOR_OPENING : 6-9 taps emergency open
  IDLE --> MOTOR_CLOSING : 3 taps -> close before shell
  MOTOR_CLOSING --> SHELL_MODE : afterCloseAction=ENTER_SHELL

  SHELL_MODE --> IDLE : 3 taps
  SHELL_MODE --> MOTOR_OPENING : 6-9 taps
  SHELL_MODE --> OTA_MODE : 10-20 taps

  MOTOR_OPENING --> IDLE
  MOTOR_CLOSING --> IDLE
  PAIRING_MODE --> IDLE
  OTA_MODE --> IDLE
```

### 7.3 Actuator states

At a high level:

- not moving;
- moving toward `OPEN`;
- moving toward `CLOSED`.

Position derived from limit switches:

- `OPEN`
- `CLOSED`
- `SENSOR_ERROR`

`SENSOR_ERROR` means any ambiguous state:

- both limit switches inactive;
- both limit switches active.

---

## 8. Core Behavioral Rules

### 8.1 Button and taps

The user interface is not based on long-press commands.
It is based on **counting discrete press events** inside a `1800 ms` window.

### 8.2 Authorization

Authorization depends on:

- BLE bond state;
- current connection state;
- RSSI hysteresis.

Current implemented behavior:

- a bonded device can become authorized when RSSI is good enough;
- authorization can be removed when RSSI drops below the exit threshold.

### 8.3 Motor movement

- motor starts with a PWM ramp `0 -> 100%` over `120 ms`;
- limit switches are ignored for the first `80 ms`;
- a limit switch only counts after it stays stable for `10 ms`;
- if the target limit is not confirmed within `800 ms`, movement rolls back to the last confirmed state.

### 8.4 Noisy limit switches

The code already assumes the limit switches can be noisy:

- raw short spikes are no longer treated as truth;
- stable state is used for decision-making.

### 8.5 Auto-close

If the case is open and authorization is lost:

1. the system arms auto-close;
2. after `60000 ms`, it gives a warning;
3. for the next `60000 ms`, it plays `cricketTone()` every `5000 ms`;
4. then it initiates closing.

### 8.6 Open-idle watchdog

If the case is open, the system is in `IDLE`, and no other activity occurs:

- after `300000 ms`, the system initiates closing.

### 8.7 OTA

OTA is only allowed if:

- the device is built with a compatible OTA partition scheme;
- rollback support is available.

While OTA is active:

- normal user input is blocked;
- the button is repurposed only for OTA cancellation;
- cancellation is available only after the startup guard window;
- active upload cannot be canceled by the button.

---

## 9. Tap Command Mapping

### 9.1 Normal mode (`IDLE`)

| Taps | Action |
|---:|---|
| 1 | `requestOpen()` |
| 2 | `requestClose()` |
| 3 | `requestShellMode()` |
| 4 | `requestPairing()` |
| 5 | error, then return to `IDLE` |
| 6-9 | `emergencyOpen()` |
| 10-20 | `requestOtaWindow()` |
| 21+ | error, then return to `IDLE` |

### 9.2 In `SHELL_MODE`

| Taps | Action |
|---:|---|
| 3 | exit `SHELL_MODE` |
| 6-9 | `emergencyOpen()` and clear shell persistence |
| 10-20 | OTA and clear shell persistence |
| other | error, remain in `SHELL_MODE` |

### 9.3 In `PAIRING_MODE`

| Taps | Action |
|---:|---|
| 2+ | stop pairing and return to `IDLE` |
| other | error, remain in `PAIRING_MODE` |

### 9.4 In OTA

Normal tap commands are disabled.
The button is only used for OTA cancellation:

- after the guard delay;
- on `2` presses within `MULTI_PRESS_WINDOW_MS`;
- only if upload and reboot are not in progress.

---

## 10. All User Stories Derived from Current Code

The list below is meant to cover **all user-facing or system-driven scenarios directly implied by the current implementation**.

### 10.1 Basic user flows

#### US-01. Open with authorization
As an authorized user, I want a single tap to open the case.

#### US-02. Idempotent open
As an authorized user, I want an already-open case not to trigger another motor movement when I request open.

#### US-03. Close on command
As a user, I want two taps to close the case regardless of authorization state.

#### US-04. Idempotent close
As a user, I want an already-closed case not to trigger another motor movement when I request close.

#### US-05. Emergency open
As a user, I want an emergency open command available via `6-9` taps.

#### US-06. Invalid 5-tap command
As a user, I want an error response when I enter the unsupported 5-tap command.

#### US-07. Excessively long command
As a user, I want the system to reject `21+` taps as an invalid command.

### 10.2 Unauthorized flows

#### US-08. Open attempt without authorization
As an unauthorized user, I want a single tap not to open the case immediately, but to enter an authorization wait state.

#### US-09. Give authorization a chance
As a system, I want to wait `3000 ms` after an unauthorized open attempt so the phone has a chance to authorize.

#### US-10. Open if authorization appears in time
As a user, I want the case to open if authorization becomes valid during the wait window.

#### US-11. Close after auth timeout
As a system, I want a failed open authorization wait to trigger close behavior instead of only error-and-idle.

### 10.3 Shell mode

#### US-12. Enter shell mode
As a service user, I want to enter `SHELL_MODE` with `3` taps.

#### US-13. Enter shell mode via pre-close
As a service user, I want the system to close the case before entering shell mode if the case is currently open.

#### US-14. Exit shell mode
As a service user, I want to exit `SHELL_MODE` with `3` taps.

#### US-15. Persist shell mode
As a service user, I want shell mode to survive a reboot.

#### US-16. Restore shell mode after reboot
As a system, I want shell mode to be restored after boot if it was persisted previously.

#### US-17. Emergency open from shell
As a service user, I want emergency open to be available from shell mode via `6-9` taps.

#### US-18. OTA from shell
As a service user, I want quick access to OTA from shell mode via `10-20` taps.

### 10.4 Pairing

#### US-19. Start pairing
As a user, I want to start BLE pairing with `4` taps.

#### US-20. Pairing while a client is already connected
As a system, I want to disconnect the current client first if pairing is requested while connected.

#### US-21. Pairing heartbeat
As a user, I want periodic audible feedback while pairing is active.

#### US-22. Successful pairing
As a user, I want pairing mode to finish and return to `IDLE` after a successful connect + bond.

#### US-23. Pairing timeout
As a system, I want pairing mode to terminate after `180000 ms` if bonding does not complete.

#### US-24. Manual pairing exit
As a user, I want to cancel pairing with `2+` taps.

#### US-25. Persist last bonded peer
As a system, I want to save the ID of the last bonded peer in storage.

### 10.5 OTA

#### US-26. Enter OTA
As a user or service engineer, I want to enter OTA mode through a multi-tap command.

#### US-27. Reject OTA on unsupported partition scheme
As a system, I want to reject OTA when rollback-capable OTA configuration is not available.

#### US-28. Open before OTA
As a system, I want to open the case before starting OTA if it is not already open.

#### US-29. Stop BLE before OTA
As a system, I want BLE authorization to be suspended before OTA to free resources.

#### US-30. Start OTA AP
As a service engineer, I want a Wi-Fi AP with OTA web UI to become available.

#### US-31. Use embedded OTA page
As a service engineer, I want the OTA page to work even if the device filesystem is unavailable.

#### US-32. HTTP authentication for OTA
As an administrator, I want the OTA page to be optionally protected with basic authentication.

#### US-33. Extend OTA window
As a system, I want the OTA deadline to be extended when the OTA window is requested again or upload activity continues.

#### US-34. Pause OTA timeout while a station is connected
As a system, I want the OTA timeout not to expire while a Wi-Fi station remains connected to the AP.

#### US-35. Close OTA window on idle timeout
As a system, I want to shut down OTA if the OTA window stays idle too long.

#### US-36. Successful OTA firmware upload
As a service engineer, I want to upload a new firmware binary through `/update` and have the device reboot on success.

#### US-37. Failed OTA firmware upload
As a service engineer, I want an explicit error response if upload or `Update.end()` fails.

#### US-38. Cancel OTA manually
As a user, I want to cancel OTA by button while OTA is active but upload has not started.

#### US-39. Protect OTA from accidental early cancellation
As a system, I want button-based OTA cancel to be ignored during the first `4000 ms`.

#### US-40. Block cancel during upload
As a system, I want OTA cancel presses to be ignored during active upload or pending reboot.

#### US-41. Validate new firmware after OTA
As a system, I want a newly booted OTA image to be explicitly marked valid after stable runtime.

#### US-42. Roll back after failed OTA validation
As a system, I want to request rollback if the new image does not pass post-boot validation.

### 10.6 BLE proximity and authorization

#### US-43. BLE advertising on startup
As a user, I want the device to be ready for reconnect or pairing after boot.

#### US-44. Authorize by RSSI
As a system, I want a bonded peer to become authorized when RSSI is strong enough.

#### US-45. Deauthorize by RSSI
As a system, I want authorization removed when RSSI falls below the lower threshold.

#### US-46. Grace period after disconnect
As a user, I do not want a brief BLE disconnect to instantly remove authorization.

#### US-47. Resume advertising after disconnect
As a system, I want advertising to resume after BLE disconnect.

#### US-48. Reconnect advertising during auto-close arming
As a system, I want reconnect advertising to be requested when authorization is lost while the case is open and auto-close is armed.

### 10.7 Automatic safety and convenience flows

#### US-49. Arm auto-close after authorization loss
As a system, I want auto-close to arm when the case is open and authorization is lost.

#### US-50. Cancel auto-close when authorization returns
As a system, I want auto-close to be canceled if authorization returns.

#### US-51. Warning before auto-close
As a user, I want an audible warning after `60000 ms` before automatic closing begins.

#### US-52. Periodic cricket tones before auto-close
As a user, I want cricket tones every `5000 ms` during the final minute before auto-close.

#### US-53. Close after full auto-close delay
As a system, I want the case to close automatically after the full auto-close timing window expires.

#### US-54. Pause auto-close during busy or motor state
As a system, I want the auto-close countdown paused while the device is not in `IDLE`.

#### US-55. Idle-open watchdog
As a system, I want the case to close if it stays open too long while idle.

#### US-56. Reset idle-open watchdog on activity
As a system, I want the open-idle timer reset on taps, BLE state changes, and other observed activity.

### 10.8 Limit switch and position flows

#### US-57. Determine position from limits on boot
As a system, I want to determine `OPEN` or `CLOSED` on boot using the limit switches.

#### US-58. Fall back to flash on ambiguous limits at boot
As a system, I want to restore state from flash if the limit switches are ambiguous at boot.

#### US-59. Default fallback to OPEN
As a system, I want to use `OPEN` as the default if limits are ambiguous and flash contains no stored state.

#### US-60. Debounce noisy limit switches
As a system, I want a limit switch state to count only after it is stable for `10 ms`.

#### US-61. Ignore startup bounce after motor start
As a system, I want to ignore limit switches during the first `80 ms` of movement.

#### US-62. Commit only confirmed results
As a system, I want a new lock state persisted only after the target result is physically confirmed.

#### US-63. Roll back on timeout
As a system, I want movement to roll back to the last confirmed state when timeout occurs without verified completion.

#### US-64. Resolve timeout by actual limit state
As a system, I want a timeout to still be committed if the target limit is actually confirmed at timeout processing time.

### 10.9 Service and operational flows

#### US-65. Non-blocking melodies
As a system, I want sounds to play without blocking the main control loop.

#### US-66. Status logging
As a service engineer, I want periodic `Serial` logs of router state, authorization, RSSI, and lock position.

#### US-67. Main-loop watchdog
As a system, I want a task watchdog to catch hangs in the main execution loop.

#### US-68. Tolerate already-initialized watchdog state
As a system, I want the firmware to keep working even if task WDT has already been initialized by the runtime/core.

---

## 11. Important Project Invariants

1. **The lock state must never be committed only from intent.**
   State becomes true only after a physically confirmed result.

2. **Authorization and BLE connection are not the same thing.**
   Authorization depends on bond, RSSI, and connection state.

3. **OTA is an isolated mode.**
   Normal user input must not interfere with an active OTA session.

4. **Shell mode is persistent.**
   It affects behavior across reboot.

5. **The FSR button is already treated as a noisy analog source.**
   The firmware is built around filtering, not around an ideal digital button.

6. **Limit switches are treated as noisy inputs.**
   The code already debounces and stabilizes them, but that does not remove the need for hardware noise mitigation.

---

## 12. Known Limitations of the Current Implementation

### 12.1 FSR limitations

- An FSR under constant preload and outdoor environmental stress remains a difficult input source.
- The code adapts, but it is still not equivalent to a clean digital button.

### 12.2 BLE proximity limitations

- RSSI is only a rough proximity heuristic.
- Real-world behavior depends heavily on phone placement, body shielding, surrounding metal, and antenna orientation.

### 12.3 Noisy limit switch limitations

- `10 ms` debounce filters short noise spikes, but it does not fix bad wiring or strong EMI.
- If noise remains stable longer than the debounce window, the system will treat it as real.

### 12.4 OTA limitations

- OTA depends on correct partitioning and rollback support.
- Without that configuration, OTA is intentionally disabled by code.

### 12.5 Flash size limitation

- The project is already close to the flash size limit.
- New large features should be added carefully.

---

## 13. Recommended Next Evolution Steps

If the project continues to evolve, the most sensible order is:

1. stabilize or replace the FSR input with a more suitable sensing method;
2. improve hardware-level noise immunity for the limit switch lines;
3. split "between limits" and true `SENSOR_ERROR` into separate domain states;
4. move all timing and mode parameters into a cleaner configuration layer;
5. add formal integration tests around the state machine.

---

## 14. Summary

`sketch_apr16a` is firmware for an `ESP32-C3` motorized lock/top-case controller where:

- the user input is a multi-tap button derived from a noisy analog sensor;
- access control is based on BLE proximity and bonding;
- the actuator is a motor with two limit switches;
- operating modes include normal, shell, pairing, and OTA;
- safety features include transactional actuator logic, auto-close, idle-open watchdog, and task watchdog;
- serviceability includes an embedded Wi-Fi OTA web UI.

At this point, this is no longer just a simple sketch. It is a full embedded state machine with persistent state, BLE-based authorization, and service workflows.
