/*
 * native-keymap's backend for Zandex (patch-native.py builds it instead of
 * keyboard_x.cc): Zandex has one keyboard layout, US (the kernel's
 * keymap.hpp), so the key map is that layout's table and no change is ever
 * reported.
 */
#include "keymapping.h"
#include "common.h"

namespace vscode_keyboard {

namespace {

struct UsKey {
  const char *code;
  const char *value;
  const char *withShift;
};

const UsKey kUsKeys[] = {
  {"KeyA", "a", "A"}, {"KeyB", "b", "B"}, {"KeyC", "c", "C"}, {"KeyD", "d", "D"},
  {"KeyE", "e", "E"}, {"KeyF", "f", "F"}, {"KeyG", "g", "G"}, {"KeyH", "h", "H"},
  {"KeyI", "i", "I"}, {"KeyJ", "j", "J"}, {"KeyK", "k", "K"}, {"KeyL", "l", "L"},
  {"KeyM", "m", "M"}, {"KeyN", "n", "N"}, {"KeyO", "o", "O"}, {"KeyP", "p", "P"},
  {"KeyQ", "q", "Q"}, {"KeyR", "r", "R"}, {"KeyS", "s", "S"}, {"KeyT", "t", "T"},
  {"KeyU", "u", "U"}, {"KeyV", "v", "V"}, {"KeyW", "w", "W"}, {"KeyX", "x", "X"},
  {"KeyY", "y", "Y"}, {"KeyZ", "z", "Z"},
  {"Digit1", "1", "!"}, {"Digit2", "2", "@"}, {"Digit3", "3", "#"}, {"Digit4", "4", "$"},
  {"Digit5", "5", "%"}, {"Digit6", "6", "^"}, {"Digit7", "7", "&"}, {"Digit8", "8", "*"},
  {"Digit9", "9", "("}, {"Digit0", "0", ")"},
  {"Enter", "\r", "\r"}, {"Escape", "\x1b", "\x1b"}, {"Backspace", "\b", "\b"},
  {"Tab", "\t", ""}, {"Space", " ", " "},
  {"Minus", "-", "_"}, {"Equal", "=", "+"}, {"BracketLeft", "[", "{"},
  {"BracketRight", "]", "}"}, {"Backslash", "\\", "|"}, {"Semicolon", ";", ":"},
  {"Quote", "'", "\""}, {"Backquote", "`", "~"}, {"Comma", ",", "<"},
  {"Period", ".", ">"}, {"Slash", "/", "?"}, {"IntlBackslash", "\\", "|"},
  {"NumpadDivide", "/", "/"}, {"NumpadMultiply", "*", "*"}, {"NumpadSubtract", "-", "-"},
  {"NumpadAdd", "+", "+"}, {"NumpadEnter", "\r", "\r"}, {"NumpadDecimal", ".", "."},
  {"Numpad1", "1", ""}, {"Numpad2", "2", ""}, {"Numpad3", "3", ""}, {"Numpad4", "4", ""},
  {"Numpad5", "5", ""}, {"Numpad6", "6", ""}, {"Numpad7", "7", ""}, {"Numpad8", "8", ""},
  {"Numpad9", "9", ""}, {"Numpad0", "0", ""}, {"NumpadEqual", "=", "="},
};

napi_value UsKeyMap(napi_env env) {
  napi_value result;
  NAPI_CALL(env, napi_create_object(env, &result));
  for (const UsKey &k : kUsKeys) {
    napi_value entry;
    NAPI_CALL(env, napi_create_object(env, &entry));
    NAPI_CALL(env, napi_set_named_property_string_utf8(env, entry, "value", k.value));
    NAPI_CALL(env, napi_set_named_property_string_utf8(env, entry, "withShift", k.withShift));
    NAPI_CALL(env, napi_set_named_property_string_utf8(env, entry, "withAltGr", ""));
    NAPI_CALL(env, napi_set_named_property_string_utf8(env, entry, "withShiftAltGr", ""));
    NAPI_CALL(env, napi_set_named_property_string_utf8(env, entry, "withLevel5", ""));
    NAPI_CALL(env, napi_set_named_property_string_utf8(env, entry, "withLevel3Level5", ""));
    NAPI_CALL(env, napi_set_named_property(env, result, k.code, entry));
  }
  return result;
}

// What X reports for a US keyboard, which VS Code's Linux keyboard code knows.
napi_value UsLayoutInfo(napi_env env) {
  napi_value result;
  NAPI_CALL(env, napi_create_object(env, &result));
  NAPI_CALL(env, napi_set_named_property_string_utf8(env, result, "model", "pc105"));
  NAPI_CALL(env, napi_set_named_property_int32(env, result, "group", 0));
  NAPI_CALL(env, napi_set_named_property_string_utf8(env, result, "layout", "us"));
  NAPI_CALL(env, napi_set_named_property_string_utf8(env, result, "variant", ""));
  NAPI_CALL(env, napi_set_named_property_string_utf8(env, result, "options", ""));
  NAPI_CALL(env, napi_set_named_property_string_utf8(env, result, "rules", "evdev"));
  return result;
}

}  // namespace

napi_value GetKeyMapImpl(napi_env env, napi_callback_info) { return UsKeyMap(env); }

napi_value GetCurrentKeyboardLayoutImpl(napi_env env, napi_callback_info) { return UsLayoutInfo(env); }

napi_value GetKeyboardLayoutsImpl(napi_env env, napi_callback_info) {
  napi_value result, entry, info = UsLayoutInfo(env), mapping = UsKeyMap(env);
  if (!info || !mapping) return NULL;
  NAPI_CALL(env, napi_create_array(env, &result));
  NAPI_CALL(env, napi_create_object(env, &entry));
  NAPI_CALL(env, napi_set_named_property(env, entry, "info", info));
  NAPI_CALL(env, napi_set_named_property(env, entry, "mapping", mapping));
  NAPI_CALL(env, napi_set_element(env, result, 0, entry));
  return result;
}

void RegisterKeyboardLayoutChangeListenerImpl(NotificationCallbackData *) {}
void DisposeKeyboardLayoutChangeListenerImpl(NotificationCallbackData *) {}

napi_value IsISOKeyboardImpl(napi_env env, napi_callback_info) { return napi_fetch_undefined(env); }

napi_value GetKeyboardBackendsImpl(napi_env env, napi_callback_info) {
  napi_value result;
  NAPI_CALL(env, napi_create_object(env, &result));
  NAPI_CALL(env, napi_set_named_property(env, result, "x11", napi_fetch_boolean(env, true)));
  NAPI_CALL(env, napi_set_named_property(env, result, "wayland", napi_fetch_boolean(env, false)));
  NAPI_CALL(env, napi_set_named_property_string_utf8(env, result, "default", "x11"));
  return result;
}

}  // namespace vscode_keyboard
