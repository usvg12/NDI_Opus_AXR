#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include "core/audio/audio_pipeline.h"
#include "core/audio/audio_sink.h"
#include "core/base/json.h"
#include "core/engine/player.h"
#include "core/render/render_loop.h"
#include "core/video/frame_sink.h"

namespace lp {

/// One screen: a source, its picture and its sound.
class Viewer final : private FrameSink {
public:
    Viewer(int id, Player::Host host, RenderLoop::Config render, int audioRate);
    ~Viewer() override;

    int id() const { return id_; }
    Player& player() { return *player_; }
    RenderLoop& renderer() { return *renderer_; }
    AudioPipeline& audio() { return audio_; }

    /// Fills `frames` interleaved stereo frames. Real-time safe. While one output is being exchanged for another
    /// both may call this: the second gets silence. After a pause it goes on with what arrives then, not with what
    /// has arrived in the meantime.
    void renderAudio(float* out, int frames);
    /// Has the engine play the sound itself, or null to leave that to somebody else.
    void setAudioSink(std::unique_ptr<AudioSink> sink);

    /// What the interface needs to know, as a JSON object. Changes are announced through Player::Host.
    void describe(JsonWriter& json) const;
    /// Measurements for the diagnostics panel, sampled whenever this is called.
    std::string statsJson();
    /// All settings in force, for diagnostic reports.
    std::string settingsJson() const;

private:
    // FrameSink: on its way from the player to the renderer.
    void submit(VideoFrame frame, int64_t dueNs) override;
    void clear() override;
    void releasePending() override;

    const int id_;
    std::atomic<bool> pictureShown_{false};  ///< The current source's picture has reached the surface.
    std::atomic<int64_t> clearedNs_{0};
    AudioPipeline audio_;
    std::mutex renderingAudio_;
    int64_t audioRenderedNs_ = 0;  ///< When it was last asked for. Guarded by renderingAudio_.
    std::mutex sinkMutex_;
    std::unique_ptr<AudioSink> sink_;
    std::unique_ptr<RenderLoop> renderer_;
    std::unique_ptr<Player> player_;  // Last: it feeds the others.
};

}  // namespace lp
