#pragma once

#include <Arduino.h>

#include "config.h"

class Buzzer {
public:
  struct Note {
    uint16_t freq;
    uint16_t dur;
    uint16_t pause;
  };

  void begin() {
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttachChannel(
        Config::PIEZO_BUZZER_PIN,
        2000,
        Config::BUZZER_RESOLUTION_BITS,
        Config::BUZZER_LEDC_CHANNEL);
    ledcAttachChannel(
        Config::PIEZO_BUZZER_RETURN_PIN,
        2000,
        Config::BUZZER_RESOLUTION_BITS,
        Config::BUZZER_LEDC_CHANNEL);
    ledcOutputInvert(Config::PIEZO_BUZZER_RETURN_PIN, false);
#elif defined(ESP32)
    ledcSetup(Config::BUZZER_LEDC_CHANNEL, 2000, Config::BUZZER_RESOLUTION_BITS);
    ledcAttachPin(Config::PIEZO_BUZZER_PIN, Config::BUZZER_LEDC_CHANNEL);
#else
    pinMode(Config::PIEZO_BUZZER_PIN, OUTPUT);
#endif
#if !defined(ESP32) || !defined(ESP_ARDUINO_VERSION_MAJOR) || ESP_ARDUINO_VERSION_MAJOR < 3
    pinMode(Config::PIEZO_BUZZER_RETURN_PIN, OUTPUT);
    digitalWrite(Config::PIEZO_BUZZER_RETURN_PIN, LOW);
#endif
    stop();
  }

  void bootMelody() { playSequence(kBoot); }

  void shortBeep() { playPressProgress(); }
  void longBeep() { playSequence(kCancel); }
  void sequence(uint8_t count) { playRepeated(kTick, count); }

  void armedTone() { playSequence(kShellOn); }
  void disarmTone() { playSequence(kShellOff); }
  void resetMelody() { playSequence(kResetPending); }
  void errorDouble() { playSequence(kError); }
  void cricketTone() { playSequence(kCricket); }
  void autoCloseWarningTone() { playSequence(kAutoCloseWarning); }
  void retryTripleHigh() { playSequence(kRetryTripleHigh); }

  void openTone() { playSequence(kOpen); }
  void closeTone() { playSequence(kClose); }

  void stop() {
    _melody = nullptr;
    _repeatMelody = nullptr;
    _repeatRemaining = 0;
    _index = 0;
    _active = false;
    _phaseOff = false;
    _nextMs = 0;
    _pauseMs = 0;
    toneOff();
  }

  void update(uint32_t now) {
    if (!_active || now < _nextMs) {
      return;
    }

    if (_phaseOff) {
      toneOff();
      _phaseOff = false;
      _nextMs = now + _pauseMs;
      return;
    }

    const Note note = _melody[_index++];
    if (note.freq == 0 && note.dur == 0) {
      if (_repeatMelody != nullptr && _repeatRemaining > 0) {
        _repeatRemaining--;
        startMelody(_repeatMelody);
        return;
      }

      stop();
      return;
    }

    play(note.freq);
    _pauseMs = note.pause;
    _phaseOff = true;
    _nextMs = now + note.dur;
  }

private:
  inline static constexpr Note kPress1[] = {{700, 35, 10}, {0, 0, 0}};
  inline static constexpr Note kPress2[] = {{820, 35, 10}, {0, 0, 0}};
  inline static constexpr Note kPress3[] = {{940, 35, 10}, {0, 0, 0}};
  inline static constexpr Note kPress4[] = {{1060, 35, 10}, {0, 0, 0}};
  inline static constexpr Note kPress5[] = {{1180, 35, 10}, {0, 0, 0}};
  inline static constexpr Note kPressOverflow[] = {{1320, 28, 8}, {0, 0, 0}};

  inline static constexpr Note kBoot[] = {
    {523, 90, 10}, {659, 90, 10}, {784, 140, 10}, {1046, 320, 20},
    {784, 180, 10}, {659, 220, 10}, {523, 420, 50}, {0, 0, 0}
  };

  inline static constexpr Note kTick[] = {{1800, 22, 8}, {0, 0, 0}};
  inline static constexpr Note kError[] = {{740, 110, 25}, {620, 140, 40}, {0, 0, 0}};
  inline static constexpr Note kCancel[] = {{900, 70, 10}, {650, 180, 30}, {0, 0, 0}};
  inline static constexpr Note kOpen[] = {{930, 55, 12}, {620, 120, 20}, {0, 0, 0}};
  inline static constexpr Note kClose[] = {{620, 55, 12}, {930, 120, 20}, {0, 0, 0}};
  inline static constexpr Note kShellOn[] = {{700, 60, 25}, {700, 60, 25}, {1200, 140, 25}, {0, 0, 0}};
  inline static constexpr Note kShellOff[] = {{1200, 60, 10}, {800, 70, 10}, {500, 140, 20}, {0, 0, 0}};
  inline static constexpr Note kResetPending[] = {{500, 80, 40}, {500, 80, 40}, {500, 80, 100}, {0, 0, 0}};
  inline static constexpr Note kRetryTripleHigh[] = {{2500, 70, 30}, {2700, 70, 30}, {2900, 90, 70}, {0, 0, 0}};
  inline static constexpr Note kCricket[] = {{2600, 18, 12}, {3200, 14, 55}, {2800, 16, 70}, {0, 0, 0}};
  inline static constexpr Note kAutoCloseWarning[] = {
    {1900, 70, 30}, {2350, 70, 30}, {2050, 70, 30}, {2500, 70, 30},
    {1950, 70, 30}, {2400, 70, 30}, {2100, 70, 30}, {2550, 70, 30},
    {2000, 70, 30}, {2450, 70, 30}, {2150, 70, 30}, {2600, 70, 30},
    {2050, 70, 30}, {2500, 70, 30}, {2200, 70, 30}, {2650, 70, 30},
    {2100, 70, 30}, {2550, 70, 30}, {2250, 70, 30}, {2700, 70, 30},
    {0, 0, 0}
  };

  void playPressProgress() {
    const uint32_t now = millis();
    if (now - _lastPressMs > Config::MULTI_PRESS_WINDOW_MS) {
      _pressStage = 0;
    }

    _lastPressMs = now;

    switch (_pressStage) {
      case 0: playSequence(kPress1); break;
      case 1: playSequence(kPress2); break;
      case 2: playSequence(kPress3); break;
      case 3: playSequence(kPress4); break;
      case 4: playSequence(kPress5); break;
      default: playSequence(kPressOverflow); break;
    }

    if (_pressStage < 255) {
      _pressStage++;
    }
  }

  void playSequence(const Note *melody) {
    _repeatMelody = nullptr;
    _repeatRemaining = 0;
    startMelody(melody);
  }

  void playRepeated(const Note *melody, uint8_t count) {
    if (count == 0) {
      return;
    }

    _repeatMelody = melody;
    _repeatRemaining = count - 1;
    startMelody(melody);
  }

  void startMelody(const Note *melody) {
    _melody = melody;
    _index = 0;
    _active = true;
    _phaseOff = false;
    _nextMs = 0;
  }

  void play(uint16_t freq) {
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    // Drive both piezo pins from the same PWM channel and invert the return pin.
    // That gives the piezo a differential swing instead of single-ended PWM.
    ledcChangeFrequency(Config::PIEZO_BUZZER_PIN, freq, Config::BUZZER_RESOLUTION_BITS);
    ledcOutputInvert(Config::PIEZO_BUZZER_RETURN_PIN, true);
    ledcWrite(Config::PIEZO_BUZZER_PIN, Config::BUZZER_DUTY);
#elif defined(ESP32)
    digitalWrite(Config::PIEZO_BUZZER_RETURN_PIN, LOW);
    ledcWriteTone(Config::BUZZER_LEDC_CHANNEL, freq);
    ledcWrite(Config::BUZZER_LEDC_CHANNEL, Config::BUZZER_DUTY);
#else
    digitalWrite(Config::PIEZO_BUZZER_RETURN_PIN, LOW);
    tone(Config::PIEZO_BUZZER_PIN, freq);
#endif
  }

  void toneOff() {
#if defined(ESP32) && defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcOutputInvert(Config::PIEZO_BUZZER_RETURN_PIN, false);
    ledcWrite(Config::PIEZO_BUZZER_PIN, 0);
#elif defined(ESP32)
    digitalWrite(Config::PIEZO_BUZZER_RETURN_PIN, LOW);
    ledcWrite(Config::BUZZER_LEDC_CHANNEL, 0);
#else
    digitalWrite(Config::PIEZO_BUZZER_RETURN_PIN, LOW);
    noTone(Config::PIEZO_BUZZER_PIN);
#endif
  }

  const Note *_melody = nullptr;
  const Note *_repeatMelody = nullptr;
  uint8_t _index = 0;
  uint8_t _repeatRemaining = 0;
  bool _active = false;
  bool _phaseOff = false;
  uint32_t _nextMs = 0;
  uint16_t _pauseMs = 0;
  uint8_t _pressStage = 0;
  uint32_t _lastPressMs = 0;
};
