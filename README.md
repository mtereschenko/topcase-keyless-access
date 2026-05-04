<div align="center">
  <img src="assets/multistrada-2013-gray.jpg" alt="Gray Ducati Multistrada 1200 GT / Granturismo 2013" width="920">
</div>

<div align="center">
  <img src="assets/boring-lootbox-logo.svg" alt="Boring Lootbox logo" width="860">
</div>

<p align="center">
  <strong>I had a very specific bike problem.</strong><br>
  This repository is my embedded answer to it.
</p>

<p align="center">
  Not a polished platform. Not an industrial control unit. Not a universal lock product.<br>
  Just one person trying to make a Ducati top-case lock behave a little less dramatically.
</p>

---

## What this is

This is the firmware for a motorized lock / top-case controller built around an `ESP32-C3`.

It currently does a few very specific things:

- reads a noisy analog press sensor;
- interprets multi-tap input;
- decides whether opening is allowed from BLE authorization / proximity;
- drives a motor with `OPEN` and `CLOSED` limit switches;
- stores the last confirmed lock state in flash;
- supports shell mode, pairing mode, and OTA updates;
- auto-closes the case if authorization disappears for long enough.

If that sounds weirdly specific, that is because it is.

---

## Why this exists

I did not start this repo because I wanted to build a reusable embedded framework.

I started it because this bike already has keyless ignition, but the top case does not.

So every single time I wanted something from the top case, the ritual looked like this:

1. get off the bike;
2. take off the gloves;
3. dig the key out of a pocket;
4. open the key;
5. unlock the case with it;
6. put the key away somewhere again;
7. do the same nonsense in reverse before riding off.

And of course, a few times I managed to leave the key in the top-case lock itself, which is exactly the kind of mistake a system like this should make less likely, not more likely.

So this repository is my attempt to give the top case the same basic convenience the bike already has:  
**keyless access, with fewer pointless steps and fewer chances to do something dumb in the rain, in gloves, or in a hurry.**

---

## What it currently does

### Core behavior

- BLE-based authorization using a bonded phone
- Motorized open / close actuator
- Transactional movement handling:
  - start move
  - verify result by limit switch
  - commit only confirmed state
  - roll back on timeout
- Stable limit-switch interpretation with debounce
- Non-blocking buzzer feedback
- Persistent lock state and shell-mode state
- OTA update mode through a local Wi-Fi access point
- Main loop watchdog

### Current interaction model

The UI is intentionally simple and slightly ridiculous: one sensor, counted taps, and a buzzer.

| Taps | Action |
|---:|---|
| 1 | Request open |
| 2 | Request close |
| 3 | Enter shell mode |
| 4 | Start BLE pairing |
| 5 | Error tone |
| 6-9 | Emergency open |
| 10-20 | Open OTA window |

Inside `shell mode`:

| Taps | Action |
|---:|---|
| 3 | Exit shell mode |
| 6-9 | Emergency open |
| 10-20 | OTA window |

This is not me claiming it is perfect UX.
This is me saying it was the smallest interface I could get away with.

---

## What it definitely is not

This repo is **not**:

- a drop-in commercial product;
- a generic smart-lock SDK;
- hardware-agnostic;
- hardened for every electrical environment;
- finished.

Some of the design decisions here exist because they solved **my** packaging, wiring, weather, glove, pocket, and motorcycle constraints.

That is also why the code contains things like:

- FSR noise handling and rebasing;
- noisy limit-switch filtering;
- shell persistence;
- OTA entry by tap count;
- weirdly specific buzzer behavior.

---

## Current hardware assumptions

From the current firmware:

| Function | Pin |
|---|---:|
| Button / FSR input | `GPIO4` |
| Piezo buzzer | `GPIO3` |
| Buzzer return | `GPIO21` |
| Motor IN1 | `GPIO5` |
| Motor IN2 | `GPIO6` |
| OPEN limit switch | `GPIO7` |
| CLOSED limit switch | `GPIO10` |

Important runtime numbers right now:

- Motor PWM: `20 kHz`
- Motor ramp duration: `120 ms`
- Motor timeout: `800 ms`
- Limit-switch debounce: `10 ms`
- Limit ignore window after motor start: `80 ms`
- Auto-close warning: after `60 s`
- Cricket reminder phase: next `60 s`, every `5 s`

---

## OTA behavior

OTA is intentionally self-contained:

- the case is opened first;
- BLE is suspended;
- the firmware starts its own Wi-Fi AP;
- the update page is served from firmware, not from a filesystem;
- upload goes through `/update`;
- the new app is validated after stable boot.

There is also a small helper script in this repo:

- [update.sh](update.sh)

---

## Repository map

| File | Responsibility |
|---|---|
| `main.ino` | top-level wiring, button sensor, OTA service, setup/loop |
| `router.cpp` / `router.h` | main state machine and tap-command routing |
| `actuator.cpp` / `actuator.h` | motor control, limit-switch logic, movement transaction |
| `authorizer.h` | BLE HID device, bonding, RSSI-based authorization |
| `buzzer.h` | non-blocking tones and melodies |
| `storage.h` | persistent state in `Preferences` |
| `config.h` | pin mapping and timing thresholds |
| `ota_page.h` | embedded OTA web page |
| `SPECIFICATION.md` | fuller code-derived spec |

---

## Build / flash note

Before you build or flash this, replace the placeholder credentials first:

- `LOCK_BLE_PAIRING_PASSKEY` in [`config.h`](config.h)
- `LOCK_OTA_AP_PASSWORD` in [`config.h`](config.h)
- if you use [`update.sh`](update.sh), also set `OTA_PUSH_PASSWORD` or replace its placeholder

I intentionally removed the real BLE pairing PIN and Wi-Fi password from the repo.

This project is currently being worked on as an Arduino-style firmware, not as a polished library package.

So the workflow is basically:

1. tweak hardware;
2. tweak thresholds;
3. read logs;
4. tweak again;
5. occasionally declare victory too early.

If you are looking for a clean "npm install and ship it" kind of repo, this is not that repo.

---

## If you want the full behavior spec

Use:

- [SPECIFICATION.md](SPECIFICATION.md)

That document describes the current code behavior more formally:

- states;
- entities;
- OTA lifecycle;
- authorization model;
- user stories;
- current constraints.

---

## Practical warning

This code drives a real motor on a real moving machine.

That means:

- noisy wiring matters;
- limit-switch noise matters;
- power integrity matters;
- false state commits matter;
- "it mostly works on the bench" is not a real validation strategy.

Use appropriate caution before copying any part of this into something you depend on mechanically.

---

## Photo note

The motorcycle photo at the top is a reference image of the gray 2013 Ducati Multistrada 1200 S Granturismo / GT-family bike that this project is visually based around.
