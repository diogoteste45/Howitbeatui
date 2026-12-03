#include <SDL3/SDL.h>
#include <jni.h>
#include <android/log.h>

#include <mutex>

namespace {
constexpr char kTag[] = "FIFA10-Touch";
std::mutex g_touch_mutex;
SDL_Joystick* g_touch_joystick = nullptr;
SDL_JoystickID g_touch_instance = 0;

bool EnsureTouchJoystick() {
  if (g_touch_joystick) return true;

  if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD)) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "SDL joystick init failed: %s", SDL_GetError());
    return false;
  }

  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
  desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  desc.vendor_id = 0xF1FA;
  desc.product_id = 0x0010;
  desc.button_mask = (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1u;
  desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1u;
  desc.name = "FIFA 10 Touch Controller";

  g_touch_instance = SDL_AttachVirtualJoystick(&desc);
  if (g_touch_instance <= 0) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "SDL virtual controller attach failed: %s", SDL_GetError());
    return false;
  }

  g_touch_joystick = SDL_OpenJoystick(g_touch_instance);
  if (!g_touch_joystick) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "SDL virtual controller open failed: %s", SDL_GetError());
    SDL_DetachVirtualJoystick(g_touch_instance);
    g_touch_instance = 0;
    return false;
  }

  SDL_SetJoystickPlayerIndex(g_touch_joystick, 0);
  __android_log_print(ANDROID_LOG_INFO, kTag,
                      "Virtual Xbox-style touch controller ready: instance=%d buttons=%d axes=%d",
                      static_cast<int>(g_touch_instance), SDL_GAMEPAD_BUTTON_COUNT,
                      SDL_GAMEPAD_AXIS_COUNT);
  return true;
}
}  // namespace

void InitializeFifaTouchController() {
  std::lock_guard<std::mutex> lock(g_touch_mutex);
  EnsureTouchJoystick();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_falido34_fifa10recomp_FifaGameActivity_nativeSetTouchButton(
    JNIEnv*, jclass, jint button, jboolean pressed) {
  std::lock_guard<std::mutex> lock(g_touch_mutex);
  if (!EnsureTouchJoystick() || button < 0 || button >= SDL_GAMEPAD_BUTTON_COUNT) return JNI_FALSE;
  const bool ok = SDL_SetJoystickVirtualButton(g_touch_joystick, button, pressed == JNI_TRUE);
  if (!ok) {
    __android_log_print(ANDROID_LOG_WARN, kTag, "set button %d failed: %s", button, SDL_GetError());
  }
  return ok ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_falido34_fifa10recomp_FifaGameActivity_nativeSetTouchAxis(
    JNIEnv*, jclass, jint axis, jfloat value) {
  std::lock_guard<std::mutex> lock(g_touch_mutex);
  if (!EnsureTouchJoystick() || axis < 0 || axis >= SDL_GAMEPAD_AXIS_COUNT) return JNI_FALSE;
  const float clamped = value < -1.0f ? -1.0f : (value > 1.0f ? 1.0f : value);
  const auto scaled = static_cast<Sint16>(clamped * 32767.0f);
  const bool ok = SDL_SetJoystickVirtualAxis(g_touch_joystick, axis, scaled);
  if (!ok) {
    __android_log_print(ANDROID_LOG_WARN, kTag, "set axis %d failed: %s", axis, SDL_GetError());
  }
  return ok ? JNI_TRUE : JNI_FALSE;
}


extern "C" JNIEXPORT void JNICALL
Java_com_falido34_fifa10recomp_FifaGameActivity_nativeSetTouchPad(
    JNIEnv*, jclass, jint left_x, jint left_y, jint right_x, jint right_y,
    jint buttons, jint left_trigger, jint right_trigger) {
  std::lock_guard<std::mutex> lock(g_touch_mutex);
  if (!EnsureTouchJoystick()) return;
  const Sint16 axes[SDL_GAMEPAD_AXIS_COUNT] = {
      static_cast<Sint16>(left_x), static_cast<Sint16>(left_y),
      static_cast<Sint16>(right_x), static_cast<Sint16>(right_y),
      static_cast<Sint16>(left_trigger == 0 ? -32768 : left_trigger),
      static_cast<Sint16>(right_trigger == 0 ? -32768 : right_trigger)};
  static Sint16 last_left_trigger = -32768;
  static Sint16 last_right_trigger = -32768;
  if (axes[4] != last_left_trigger || axes[5] != last_right_trigger) {
    __android_log_print(ANDROID_LOG_INFO, kTag, "touch trigger axes raw: LT=%d RT=%d",
                        static_cast<int>(axes[4]), static_cast<int>(axes[5]));
    last_left_trigger = axes[4];
    last_right_trigger = axes[5];
  }
  for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i) {
    if (!SDL_SetJoystickVirtualAxis(g_touch_joystick, i, axes[i])) {
      __android_log_print(ANDROID_LOG_WARN, kTag,
                          "set virtual gamepad axis %d failed: %s", i, SDL_GetError());
    }
  }
  for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
    if (!SDL_SetJoystickVirtualButton(g_touch_joystick, i, (buttons & (1 << i)) != 0)) {
      __android_log_print(ANDROID_LOG_WARN, kTag,
                          "set virtual gamepad button %d failed: %s", i, SDL_GetError());
    }
  }
}
