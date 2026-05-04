#pragma once

#include <Arduino.h>
#include <Preferences.h>

class LockStorage {
public:
  bool loadOpenState(bool &value) {
    return readBool("open", value);
  }

  bool saveOpenState(bool value) {
    return writeBoolIfChanged("open", value);
  }

  bool loadShellMode(bool &value) {
    return readBool("shell", value);
  }

  bool saveShellMode(bool value) {
    return writeBoolIfChanged("shell", value);
  }

  bool loadLastBondedPeer(String &value) {
    return readString("peer", value);
  }

  bool saveLastBondedPeer(const String &value) {
    return writeStringIfChanged("peer", value);
  }

  bool clearPairingState() {
    return removeKey("peer");
  }

private:
  static constexpr const char *kNamespace = "lock";

  bool readBool(const char *key, bool &value) {
    Preferences prefs;
    if (!prefs.begin(kNamespace, true)) {
      return false;
    }

    if (!prefs.isKey(key)) {
      prefs.end();
      return false;
    }

    value = prefs.getBool(key, false);
    prefs.end();
    return true;
  }

  bool writeBoolIfChanged(const char *key, bool value) {
    Preferences prefs;
    if (!prefs.begin(kNamespace, false)) {
      return false;
    }

    if (prefs.isKey(key) && prefs.getBool(key, !value) == value) {
      prefs.end();
      return true;
    }

    const size_t written = prefs.putBool(key, value);
    prefs.end();
    return written == sizeof(uint8_t);
  }

  bool readString(const char *key, String &value) {
    Preferences prefs;
    if (!prefs.begin(kNamespace, true)) {
      return false;
    }

    if (!prefs.isKey(key)) {
      prefs.end();
      return false;
    }

    value = prefs.getString(key, "");
    prefs.end();
    return true;
  }

  bool writeStringIfChanged(const char *key, const String &value) {
    Preferences prefs;
    if (!prefs.begin(kNamespace, false)) {
      return false;
    }

    if (prefs.isKey(key) && prefs.getString(key, "") == value) {
      prefs.end();
      return true;
    }

    const size_t written = prefs.putString(key, value);
    prefs.end();
    return written == value.length();
  }

  bool removeKey(const char *key) {
    Preferences prefs;
    if (!prefs.begin(kNamespace, false)) {
      return false;
    }

    bool ok = true;
    if (prefs.isKey(key)) {
      ok = prefs.remove(key);
    }
    prefs.end();
    return ok;
  }
};
