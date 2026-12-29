#pragma once

#include <dlfcn.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <string>

#include "core/ndi/ndi_runtime.h"
#include "tests/testing.h"

namespace lptest {

/// Path of a genuine NDI runtime to test against, from LP_NDI_RUNTIME. It cannot be redistributed, so tests
/// that need it are skipped when it is absent.
inline std::string realRuntimePath() {
    const char* path = std::getenv("LP_NDI_RUNTIME");
    if (!path || !*path) SKIP("set LP_NDI_RUNTIME to the path of an NDI runtime library to run this test");
    return path;
}

/// The sending half of the NDI API, which the engine itself has no use for.
class NdiSender {
public:
    explicit NdiSender(const std::string& channel, bool clockVideo = false, const char* groups = nullptr) {
        void* lib = dlopen(realRuntimePath().c_str(), RTLD_NOW);
        REQUIRE(lib != nullptr);
#define LP_SYMBOL(name) name##_ = reinterpret_cast<decltype(name##_)>(dlsym(lib, "NDIlib_" #name)); REQUIRE(name##_ != nullptr)
        LP_SYMBOL(send_create);
        LP_SYMBOL(send_destroy);
        LP_SYMBOL(send_send_video_v2);
        LP_SYMBOL(send_send_audio_v3);
        LP_SYMBOL(send_send_metadata);
        LP_SYMBOL(send_get_no_connections);
        LP_SYMBOL(send_get_source_name);
        LP_SYMBOL(send_get_tally);
        LP_SYMBOL(send_capture);
        LP_SYMBOL(send_free_metadata);
        LP_SYMBOL(send_add_connection_metadata);
#undef LP_SYMBOL
        const std::string unique = channel + "-" + std::to_string(getpid());  // Names must be unique on the machine.
        NDIlib_send_create_t settings;
        settings.p_ndi_name = unique.c_str();
        settings.p_groups = groups;
        settings.clock_video = clockVideo;
        settings.clock_audio = false;
        instance_ = send_create_(&settings);
        if (!instance_) SKIP("the NDI runtime could not create a sender (is avahi-daemon running?)");
        const NDIlib_source_t* source = send_get_source_name_(instance_);
        name = source->p_ndi_name;
        url = source->p_url_address ? source->p_url_address : "";
    }
    ~NdiSender() {
        if (instance_) send_destroy_(instance_);
    }
    NdiSender(const NdiSender&) = delete;
    NdiSender& operator=(const NdiSender&) = delete;

    void video(const NDIlib_video_frame_v2_t& frame) { send_send_video_v2_(instance_, &frame); }
    void audio(const NDIlib_audio_frame_v3_t& frame) { send_send_audio_v3_(instance_, &frame); }
    void metadata(std::string xml) {
        NDIlib_metadata_frame_t frame;
        frame.length = static_cast<int>(xml.size() + 1);
        frame.p_data = xml.data();
        send_send_metadata_(instance_, &frame);
    }
    /// Tells every receiver that connects, now and in future.
    void introduce(std::string xml) {
        NDIlib_metadata_frame_t frame;
        frame.p_data = xml.data();
        send_add_connection_metadata_(instance_, &frame);
    }
    /// What a receiver has to say, or "" if it says nothing in time.
    std::string hear(uint32_t timeoutMs) {
        NDIlib_metadata_frame_t frame;
        if (send_capture_(instance_, &frame, timeoutMs) != NDIlib_frame_type_metadata || !frame.p_data) return {};
        std::string xml = frame.p_data;
        send_free_metadata_(instance_, &frame);
        return xml;
    }
    int connections(uint32_t timeoutMs = 0) { return send_get_no_connections_(instance_, timeoutMs); }
    NDIlib_tally_t tally() {
        NDIlib_tally_t t;
        send_get_tally_(instance_, &t, 0);
        return t;
    }

    std::string name, url;

private:
    NDIlib_send_instance_t instance_ = nullptr;
    decltype(&::NDIlib_send_create) send_create_ = nullptr;
    decltype(&::NDIlib_send_destroy) send_destroy_ = nullptr;
    decltype(&::NDIlib_send_send_video_v2) send_send_video_v2_ = nullptr;
    decltype(&::NDIlib_send_send_audio_v3) send_send_audio_v3_ = nullptr;
    decltype(&::NDIlib_send_send_metadata) send_send_metadata_ = nullptr;
    decltype(&::NDIlib_send_get_no_connections) send_get_no_connections_ = nullptr;
    decltype(&::NDIlib_send_get_source_name) send_get_source_name_ = nullptr;
    decltype(&::NDIlib_send_get_tally) send_get_tally_ = nullptr;
    decltype(&::NDIlib_send_capture) send_capture_ = nullptr;
    decltype(&::NDIlib_send_free_metadata) send_free_metadata_ = nullptr;
    decltype(&::NDIlib_send_add_connection_metadata) send_add_connection_metadata_ = nullptr;
};

}  // namespace lptest
