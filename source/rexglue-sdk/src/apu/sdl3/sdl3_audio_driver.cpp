#include "apu/sdl3/sdl3_audio_driver.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>

#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif

#include <rex/apu/audio_driver.h>
#include <rex/logging/log_category.h>
#include <rex/platform/perf.h>
#include <rex/driver.h>
#include <rex/driver_context.h>
#include <rex/driver_registration.h>

namespace rex::apu::sdl3 {

namespace {

std::unique_ptr<IDriver> CreateDriver() {
  return std::make_unique<SDL3AudioDriver>();
}

#ifndef __ANDROID__
void SDLCALL OnPull(void* userdata, SDL_AudioStream* stream, int additional_amount, int) {
  static_cast<SDL3AudioDriver*>(userdata)->Pull(stream, additional_amount);
}
#endif

constexpr std::array<DriverRegistration, 1> kDrivers = {
    DriverRegistration{DriverType::kAudio, "sdl3", {}, &CreateDriver}};

}  // namespace

std::string_view SDL3AudioDriver::GetName() const {
  return "sdl3";
}

#ifdef __ANDROID__

Result<void> SDL3AudioDriver::Initialize(IDriverContext& context) {
  (void)context;
  return Ok();
}

void SDL3AudioDriver::Shutdown() { CloseDevice(); }

aaudio_data_callback_result_t SDL3AudioDriver::DataCallback(AAudioStream*, void* userdata,
                                                            void* audio_data, int32_t frames) {
  auto* self = static_cast<SDL3AudioDriver*>(userdata);
  if (!self || !audio_data || frames <= 0 || !self->fill_ || self->channels_ == 0) {
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
  }
  auto* output = static_cast<f32*>(audio_data);
  const size_t count = static_cast<size_t>(frames) * self->channels_;
  self->fill_(std::span<f32>(output, count), self->channels_);
  return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void SDL3AudioDriver::ErrorCallback(AAudioStream*, void* userdata, aaudio_result_t error) {
  auto* self = static_cast<SDL3AudioDriver*>(userdata);
  if (self && error == AAUDIO_ERROR_DISCONNECTED) {
    self->device_lost_.store(true, std::memory_order_release);
  }
  __android_log_print(ANDROID_LOG_WARN, "FIFA10-AAudio", "AAudio error: %s",
                      AAudio_convertResultToText(error));
}

Result<u32> SDL3AudioDriver::OpenDevice(u32 channels, AudioFill fill) {
  CloseDevice();
  // The Android path deliberately opens the physical stereo endpoint directly.
  // This avoids SDL3's queued SDL_AudioStream conversion layer on Android.
  channels_ = 2;
  fill_ = std::move(fill);
  device_lost_.store(false, std::memory_order_release);
  AAudioStreamBuilder* builder = nullptr;
  aaudio_result_t result = AAudio_createStreamBuilder(&builder);
  if (result != AAUDIO_OK || !builder) {
    channels_ = 0;
    fill_ = nullptr;
    return Err<u32>(ErrorCategory::kPlatform,
                    std::format("AAudio_createStreamBuilder failed: {}", AAudio_convertResultToText(result)));
  }
  AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
  AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
  AAudioStreamBuilder_setSampleRate(builder, static_cast<int32_t>(kAudioSampleRate));
  AAudioStreamBuilder_setChannelCount(builder, 2);
  AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
  AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
  AAudioStreamBuilder_setDataCallback(builder, &SDL3AudioDriver::DataCallback, this);
  AAudioStreamBuilder_setErrorCallback(builder, &SDL3AudioDriver::ErrorCallback, this);
  result = AAudioStreamBuilder_openStream(builder, &stream_);
  AAudioStreamBuilder_delete(builder);
  if (result != AAUDIO_OK || !stream_) {
    stream_ = nullptr;
    channels_ = 0;
    fill_ = nullptr;
    return Err<u32>(ErrorCategory::kPlatform,
                    std::format("AAudio openStream failed: {}", AAudio_convertResultToText(result)));
  }
  const int32_t burst = AAudioStream_getFramesPerBurst(stream_);
  if (burst > 0) {
    AAudioStream_setBufferSizeInFrames(stream_, burst * 2);
  }
  result = AAudioStream_requestStart(stream_);
  if (result != AAUDIO_OK) {
    AAudioStream_close(stream_);
    stream_ = nullptr;
    channels_ = 0;
    fill_ = nullptr;
    return Err<u32>(ErrorCategory::kPlatform,
                    std::format("AAudio requestStart failed: {}", AAudio_convertResultToText(result)));
  }
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-AAudio",
                      "Direct AAudio active: rate=%d channels=%d format=%d burst=%d buffer=%d",
                      AAudioStream_getSampleRate(stream_), AAudioStream_getChannelCount(stream_),
                      AAudioStream_getFormat(stream_), burst,
                      AAudioStream_getBufferSizeInFrames(stream_));
  (void)channels;
  return 2u;
}

void SDL3AudioDriver::CloseDevice() {
  if (stream_) {
    AAudioStream_requestStop(stream_);
    AAudioStream_close(stream_);
    stream_ = nullptr;
  }
  channels_ = 0;
  fill_ = nullptr;
}

bool SDL3AudioDriver::IsDeviceLost() const {
  return device_lost_.load(std::memory_order_acquire) ||
         (stream_ && AAudioStream_getState(stream_) == AAUDIO_STREAM_STATE_DISCONNECTED);
}

#else

Result<void> SDL3AudioDriver::Initialize(IDriverContext& context) {
  context_ = &context;
  Result<void> result = Ok();
  const Result<void> ran = context.RunOnUIThread([&result] {
    SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "playback");
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
      result = Err(ErrorCategory::kPlatform,
                   std::format("SDL_InitSubSystem(SDL_INIT_AUDIO) failed: {}", SDL_GetError()));
    }
  });
  if (!ran) {
    return ran;
  }
  return result;
}

void SDL3AudioDriver::Shutdown() {
  CloseDevice();
  if (context_) {
    if (const auto quit = context_->RunOnUIThread([] { SDL_QuitSubSystem(SDL_INIT_AUDIO); });
        !quit) {
      REXAPU_WARN("SDL audio was not stopped, {}", quit.error().message);
    }
    context_ = nullptr;
  }
}

Result<u32> SDL3AudioDriver::OpenDevice(u32 channels, AudioFill fill) {
  CloseDevice();
  fill_ = std::move(fill);
  SDL_AudioSpec spec = {};
  spec.freq = static_cast<int>(kAudioSampleRate);
  spec.format = SDL_AUDIO_F32;
  spec.channels = static_cast<int>(channels);
  channels_ = channels;
  stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &OnPull, this);
  if (!stream_) {
    channels_ = 0;
    return Err<u32>(ErrorCategory::kPlatform,
                    std::format("SDL_OpenAudioDeviceStream() failed: {}", SDL_GetError()));
  }
  SDL_AudioSpec device = {};
  if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream_), &device, nullptr) &&
      device.channels <= 2 && channels > 2) {
    SDL_DestroyAudioStream(stream_);
    spec.channels = 2;
    channels_ = 2;
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &OnPull, this);
    if (!stream_) {
      channels_ = 0;
      return Err<u32>(ErrorCategory::kPlatform,
                      std::format("SDL_OpenAudioDeviceStream() stereo failed: {}", SDL_GetError()));
    }
  }
  SDL_AudioSpec actual_device = {};
  if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream_), &actual_device, nullptr)) {
    REXAPU_INFO("Android SDL audio output: requested={}Hz F32 {}ch, device={}Hz format={} channels={}",
                kAudioSampleRate, channels_, actual_device.freq,
                static_cast<int>(actual_device.format), actual_device.channels);
  } else {
    REXAPU_WARN("Could not query Android audio output format: {}", SDL_GetError());
  }
  if (!SDL_ResumeAudioStreamDevice(stream_)) {
    const std::string why = SDL_GetError();
    CloseDevice();
    return Err<u32>(ErrorCategory::kPlatform,
                    std::format("SDL_ResumeAudioStreamDevice() failed: {}", why));
  }
  return channels_;
}

void SDL3AudioDriver::CloseDevice() {
  if (stream_) {
    SDL_DestroyAudioStream(stream_);
    stream_ = nullptr;
  }
  channels_ = 0;
  fill_ = nullptr;
}

bool SDL3AudioDriver::IsDeviceLost() const {
  return stream_ && SDL_GetAudioStreamDevice(stream_) == 0;
}

void SDL3AudioDriver::Pull(SDL_AudioStream* stream, int additional_amount) {
  // SDL may call during device teardown; never divide by a cleared channel count.
  const u32 channels = channels_;
  if (!stream || channels == 0 || !fill_ || additional_amount <= 0) {
    return;
  }
  const u32 samples = static_cast<u32>(additional_amount) / sizeof(f32);
  const u32 count = samples - samples % channels;
  if (count == 0) {
    return;
  }
  scratch_.resize(count);
  fill_(std::span<f32>(scratch_.data(), count), channels);
  if (!SDL_PutAudioStreamData(stream, scratch_.data(), static_cast<int>(count * sizeof(f32)))) {
    static std::atomic<u32> failures{0};
    const u32 total = failures.fetch_add(1, std::memory_order_relaxed) + 1;
    if (total == 1 || (total % 100) == 0) {
      REXAPU_WARN("SDL audio stream rejected output data ({} failures): {}", total, SDL_GetError());
    }
  }
}

#endif

std::string_view SDL3AudioProvider::GetName() const {
  return "rexapu-sdl3";
}

Result<void> SDL3AudioProvider::Connect(IInterfaceFactory&) {
  rex::memory::SetTagName(rex::apu::kAPU, "APU");
  for (const char* name : {"audio_frame_latency_us", "buffer_queue_depth"}) {
    if (auto counter = rex::platform::RegisterCounter(name); !counter) {
      REXAPU_WARN("{}", counter.error().message);
    }
  }
  return Ok();
}

void SDL3AudioProvider::Disconnect() {}

Result<void> SDL3AudioProvider::Init() {
  return Ok();
}

void SDL3AudioProvider::Shutdown() {}

std::span<const DriverRegistration> SDL3AudioProvider::GetDrivers() const {
  return kDrivers;
}

}  // namespace rex::apu::sdl3

REX_DECLARE_MODULE(rex::apu::sdl3::SDL3AudioProvider)
