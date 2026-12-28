#pragma once

#include <jni.h>

#include <cstdint>
#include <functional>
#include <memory>

#include "core/audio/audio_sink.h"
#include "core/render/surface_target.h"

/// What the JNI layer needs from the system underneath. android/platform_android.cpp is the real thing;
/// tests/jni_host has a stand-in, so that the Kotlin API can be tested against the real engine on any computer.
namespace lp::platform {

/// Wraps an android.view.Surface. Null if it is not usable.
std::shared_ptr<PresentationWindow> windowFrom(JNIEnv* env, jobject surface);

/// Plays what `render` produces by the shortest route to the speakers. Never null; if there is no way to play
/// right now it keeps trying.
std::unique_ptr<AudioSink> openDirectAudio(std::function<void(float* out, int frames)> render, int sampleRate);

/// Tells the system how long the calling thread took to do work that comes up every `intervalNs`.
void reportWork(int64_t workNs, int64_t intervalNs);

}  // namespace lp::platform
