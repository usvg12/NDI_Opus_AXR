#include "tests/fake_ndi/fake_ndi.h"

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include "Processing.NDI.Lib.h"
#pragma GCC diagnostic pop

#define FAKE_EXPORT extern "C" __attribute__((visibility("default")))

namespace {

struct Finder {
    std::vector<std::pair<std::string, std::string>> snapshot;
    std::vector<NDIlib_source_t> list;
    uint64_t seen = 0;
};

struct Receiver {
    uint64_t statusSeen = 0;
    std::string source;
};

struct Advertiser {
    std::set<NDIlib_recv_instance_t> receivers;
};

struct PendingAudio {
    int sampleRate, channels, samples;
    float value;
};

struct PendingMetadata {
    std::string xml;
    int length;
};

/// Memory handed to the engine. The guard bytes catch reads and writes past the end under a sanitizer.
struct Loan {
    NDIlib_recv_instance_t owner;
    std::unique_ptr<uint8_t[]> data;
    std::string metadata;
};

class Fake final : public FakeNdi {
    template <class F>
    auto get(F f) const {
        std::lock_guard lock(mutex_);
        return f();
    }
    template <class T, class V>
    void set(T& target, V value) {
        std::lock_guard lock(mutex_);
        target = static_cast<T>(value);
    }

public:
    /// Tests in other languages have no way to call setSources(): "name=url;name=url" in LP_FAKE_NDI_SOURCES.
    Fake() {
        const char* list = std::getenv("LP_FAKE_NDI_SOURCES");
        std::istringstream entries(list ? list : "");
        for (std::string entry; std::getline(entries, entry, ';');) {
            const auto split = entry.find('=');
            if (split != std::string::npos) sources_.emplace_back(entry.substr(0, split), entry.substr(split + 1));
        }
    }

    void reset() override {
        std::lock_guard lock(mutex_);
        sources_.clear();
        ++sourcesVersion_;
        connected_ = ptz_ = broken_ = initializeFails_ = false;
        ++statusVersion_;
        finderFailures_ = receiverFailures_ = 0;
        droppedVideo_ = totalVideo_ = totalAudio_ = 0;
        queuedVideo_ = 0;
        video_.clear();
        audio_.clear();
        metadata_.clear();
        receiversCreated_ = findersCreated_ = 0;
        captureCalls_ = 0;
        misuse_.clear();
        last_ = {};
        sent_.clear();
        connection_.clear();
        tally_ = {false, false};
        ptzLog_.clear();
        ptzTargets_.clear();
        lastServer_.clear();
        cv_.notify_all();
    }

    void setVersion(const std::string& text) override { set(version_, text); }

    void setSources(std::vector<std::pair<std::string, std::string>> s) override {
        std::lock_guard lock(mutex_);
        sources_ = std::move(s);
        ++sourcesVersion_;
        cv_.notify_all();
    }
    void setConnected(bool c) override { changeStatus(connected_, c); }
    void setPtzSupported(bool p) override { changeStatus(ptz_, p); }
    void setWebControl(const std::string& address) override { changeStatus(webControl_, address); }
    void setBroken(bool b) override {
        std::lock_guard lock(mutex_);
        broken_ = b;
        cv_.notify_all();
    }
    void failNextFinders(int n) override { set(finderFailures_, n); }
    void failNextReceivers(int n) override { set(receiverFailures_, n); }
    void failInitialize(bool f) override { set(initializeFails_, f); }
    void setDropped(int64_t v) override { set(droppedVideo_, v); }
    void setQueued(int v) override { set(queuedVideo_, v); }

    void pushVideo(const FakeVideoFrame& f) override {
        std::lock_guard lock(mutex_);
        video_.push_back(f);
        ++totalVideo_;
        cv_.notify_all();
    }
    void pushAudio(int rate, int channels, int samples, float value) override {
        std::lock_guard lock(mutex_);
        audio_.push_back({rate, channels, samples, value});
        ++totalAudio_;
        cv_.notify_all();
    }
    void pushMetadata(const std::string& xml, int length) override {
        std::lock_guard lock(mutex_);
        metadata_.push_back({xml, length < 0 ? static_cast<int>(xml.size() + 1) : length});
        cv_.notify_all();
    }

    int outstandingFrames() const override { return get([&] { return static_cast<int>(loans_.size()); }); }
    int liveReceivers() const override { return get([&] { return static_cast<int>(receivers_.size()); }); }
    int liveFinders() const override { return get([&] { return static_cast<int>(finders_.size()); }); }
    int liveAdvertisers() const override { return get([&] { return static_cast<int>(advertisers_.size()); }); }
    int advertisedReceivers() const override {
        return get([&] {
            std::size_t n = 0;
            for (const auto& [key, advertiser] : advertisers_) n += advertiser->receivers.size();
            return static_cast<int>(n);
        });
    }
    std::string lastDiscoveryServer() const override { return get([&] { return lastServer_; }); }
    int receiversCreated() const override { return get([&] { return receiversCreated_; }); }
    int findersCreated() const override { return get([&] { return findersCreated_; }); }
    int64_t captureCalls() const override { return get([&] { return captureCalls_; }); }
    int pendingVideo() const override { return get([&] { return static_cast<int>(video_.size()); }); }
    int pendingAudio() const override { return get([&] { return static_cast<int>(audio_.size()); }); }
    std::vector<std::string> misuse() const override { return get([&] { return misuse_; }); }
    FakeReceiverSettings lastReceiver() const override { return get([&] { return last_; }); }
    std::vector<std::string> sentMetadata() const override { return get([&] { return sent_; }); }
    std::vector<std::string> connectionMetadata() const override { return get([&] { return connection_; }); }
    std::pair<bool, bool> tally() const override { return get([&] { return tally_; }); }
    std::vector<std::string> ptzLog() const override { return get([&] { return ptzLog_; }); }
    std::vector<std::string> ptzTargets() const override { return get([&] { return ptzTargets_; }); }

    // ---------------------------------------------------------------------------------------------------
    // The NDI side

    bool initialize() { return get([&] { return !initializeFails_; }); }
    const char* version() { return get([&] { return version_.c_str(); }); }

    NDIlib_find_instance_t findCreate() {
        std::lock_guard lock(mutex_);
        if (finderFailures_ > 0) {
            --finderFailures_;
            return nullptr;
        }
        auto finder = std::make_unique<Finder>();
        auto* raw = finder.get();
        finders_[raw] = std::move(finder);
        ++findersCreated_;
        return reinterpret_cast<NDIlib_find_instance_t>(raw);
    }

    void findDestroy(NDIlib_find_instance_t p) {
        std::lock_guard lock(mutex_);
        if (!finders_.erase(reinterpret_cast<Finder*>(p))) misuse_.push_back("destroyed an unknown finder");
    }

    bool findWait(NDIlib_find_instance_t p, uint32_t ms) {
        std::unique_lock lock(mutex_);
        Finder* f = finder(p);
        if (!f) return false;
        return cv_.wait_for(lock, std::chrono::milliseconds(ms), [&] { return f->seen != sourcesVersion_; });
    }

    const NDIlib_source_t* findSources(NDIlib_find_instance_t p, uint32_t* count) {
        std::lock_guard lock(mutex_);
        Finder* f = finder(p);
        *count = 0;
        if (!f) return nullptr;
        f->seen = sourcesVersion_;
        // The previous list becomes invalid here, as documented: rebuilding it lets a sanitizer notice misuse.
        f->list = {};
        f->snapshot = {};
        f->snapshot = sources_;
        for (const auto& [name, url] : f->snapshot) {
            NDIlib_source_t s;
            s.p_ndi_name = name.c_str();
            s.p_url_address = url.empty() ? nullptr : url.c_str();
            f->list.push_back(s);
        }
        *count = static_cast<uint32_t>(f->list.size());
        return f->list.empty() ? nullptr : f->list.data();
    }

    NDIlib_recv_instance_t recvCreate(const NDIlib_recv_create_v3_t* settings) {
        std::lock_guard lock(mutex_);
        if (receiverFailures_ > 0) {
            --receiverFailures_;
            return nullptr;
        }
        const auto text = [](const char* s) { return std::string(s ? s : ""); };
        last_ = {text(settings->source_to_connect_to.p_ndi_name), text(settings->source_to_connect_to.p_url_address),
                 text(settings->p_ndi_recv_name), static_cast<int>(settings->color_format),
                 static_cast<int>(settings->bandwidth), settings->allow_video_fields};
        ++receiversCreated_;
        auto r = std::make_unique<Receiver>();
        r->source = last_.sourceName;
        auto* raw = reinterpret_cast<NDIlib_recv_instance_t>(r.get());
        receivers_[raw] = std::move(r);
        return raw;
    }

    void recvDestroy(NDIlib_recv_instance_t p) {
        std::lock_guard lock(mutex_);
        for (const auto& [data, loan] : loans_) {
            if (loan.owner == p) misuse_.push_back("destroyed a receiver while its frames were in use");
        }
        if (capturing_.count(p)) misuse_.push_back("destroyed a receiver during a capture");
        for (const auto& [key, advertiser] : advertisers_) {
            if (advertiser->receivers.count(p)) misuse_.push_back("destroyed a receiver that is still advertised");
        }
        if (!receivers_.erase(p)) misuse_.push_back("destroyed an unknown receiver");
    }

    NDIlib_recv_advertiser_instance_t advertiserCreate(const NDIlib_recv_advertiser_create_t* settings) {
        std::lock_guard lock(mutex_);
        lastServer_ = settings && settings->p_url_address ? settings->p_url_address : "";
        auto advertiser = std::make_unique<Advertiser>();
        auto* raw = reinterpret_cast<NDIlib_recv_advertiser_instance_t>(advertiser.get());
        advertisers_[raw] = std::move(advertiser);
        return raw;
    }

    void advertiserDestroy(NDIlib_recv_advertiser_instance_t p) {
        std::lock_guard lock(mutex_);
        const auto it = advertisers_.find(p);
        if (it == advertisers_.end()) {
            misuse_.push_back("destroyed an unknown advertiser");
            return;
        }
        if (!it->second->receivers.empty()) misuse_.push_back("destroyed an advertiser that still had receivers");
        advertisers_.erase(it);
    }

    bool advertise(NDIlib_recv_advertiser_instance_t p, NDIlib_recv_instance_t receiver, bool add) {
        std::lock_guard lock(mutex_);
        const auto it = advertisers_.find(p);
        if (it == advertisers_.end() || !receivers_.count(receiver)) {
            misuse_.push_back("advertised something unknown");
            return false;
        }
        return add ? it->second->receivers.insert(receiver).second : it->second->receivers.erase(receiver) > 0;
    }

    NDIlib_frame_type_e capture(NDIlib_recv_instance_t p, NDIlib_video_frame_v2_t* v, NDIlib_audio_frame_v3_t* a,
                                NDIlib_metadata_frame_t* m, uint32_t ms) {
        std::unique_lock lock(mutex_);
        ++captureCalls_;
        auto it = receivers_.find(p);
        if (it == receivers_.end()) {
            misuse_.push_back("captured from an unknown receiver");
            return NDIlib_frame_type_error;
        }
        Receiver& r = *it->second;
        capturing_.insert(p);
        const auto ready = [&] {
            return broken_ || (v && !video_.empty()) || (a && !audio_.empty()) || (m && !metadata_.empty()) ||
                   (m && r.statusSeen != statusVersion_);
        };
        cv_.wait_for(lock, std::chrono::milliseconds(ms), ready);
        capturing_.erase(capturing_.find(p));

        if (broken_) return NDIlib_frame_type_error;
        if (m && r.statusSeen != statusVersion_) {
            r.statusSeen = statusVersion_;
            return NDIlib_frame_type_status_change;
        }
        if (v && !video_.empty()) return lendVideo(p, *v);
        if (a && !audio_.empty()) return lendAudio(p, *a);
        if (m && !metadata_.empty()) return lendMetadata(p, *m);
        return NDIlib_frame_type_none;
    }

    void giveBack(NDIlib_recv_instance_t p, const void* data, const char* kind) {
        std::lock_guard lock(mutex_);
        const auto it = loans_.find(data);
        if (it == loans_.end()) {
            misuse_.push_back(std::string("returned an unknown ") + kind + " frame (twice?)");
            return;
        }
        if (it->second.owner != p) misuse_.push_back(std::string("returned a ") + kind + " frame to the wrong receiver");
        loans_.erase(it);
    }

    void sendMetadata(const NDIlib_metadata_frame_t* f) { append(sent_, f->p_data); }
    void addConnectionMetadata(const NDIlib_metadata_frame_t* f) { append(connection_, f->p_data); }
    void setTally(const NDIlib_tally_t* t) { set(tally_, std::pair<bool, bool>(t->on_program, t->on_preview)); }
    bool ptz(NDIlib_recv_instance_t p, std::string entry) {
        std::lock_guard lock(mutex_);
        ptzLog_.push_back(std::move(entry));
        ptzTargets_.push_back(receivers_.at(p)->source);
        return true;
    }

    void performance(NDIlib_recv_performance_t* total, NDIlib_recv_performance_t* dropped) {
        std::lock_guard lock(mutex_);
        if (total) *total = {};
        if (dropped) *dropped = {};
        if (total) total->video_frames = totalVideo_, total->audio_frames = totalAudio_;
        if (dropped) dropped->video_frames = droppedVideo_;
    }
    int queued() { return get([&] { return queuedVideo_; }); }
    int connections() { return get([&] { return connected_ ? 1 : 0; }); }
    bool ptzSupported() { return get([&] { return ptz_; }); }

    const char* webControl() {
        std::lock_guard lock(mutex_);
        if (webControl_.empty()) return nullptr;
        char* text = new char[webControl_.size() + 1];
        std::strcpy(text, webControl_.c_str());
        strings_.insert(text);
        return text;
    }
    void freeString(const char* s) {
        std::lock_guard lock(mutex_);
        if (!strings_.erase(s)) misuse_.push_back("freed an unknown string");
        else delete[] s;
    }

private:
    template <class T>
    void changeStatus(T& target, const T& value) {
        std::lock_guard lock(mutex_);
        target = value;
        ++statusVersion_;
        cv_.notify_all();
    }
    void append(std::vector<std::string>& to, std::string value) {
        std::lock_guard lock(mutex_);
        to.push_back(std::move(value));
    }

    Finder* finder(NDIlib_find_instance_t p) {
        const auto it = finders_.find(reinterpret_cast<Finder*>(p));
        if (it == finders_.end()) {
            misuse_.push_back("used an unknown finder");
            return nullptr;
        }
        return it->second.get();
    }

    uint8_t* lend(NDIlib_recv_instance_t p, std::size_t bytes, std::string metadata) {
        auto data = std::make_unique<uint8_t[]>(bytes + 1);
        uint8_t* raw = data.get();
        loans_[raw] = {p, std::move(data), std::move(metadata)};
        return raw;
    }

    NDIlib_frame_type_e lendVideo(NDIlib_recv_instance_t p, NDIlib_video_frame_v2_t& v) {
        const FakeVideoFrame f = video_.front();
        video_.pop_front();
        const auto fourCC = f.fourCC ? static_cast<NDIlib_FourCC_video_type_e>(f.fourCC) : NDIlib_FourCC_video_type_UYVY;
        const int stride = f.stride > 0 ? f.stride : static_cast<int>(static_cast<unsigned>(f.width) * 2);  // May wrap: some tests want that.
        const bool sane = f.width > 0 && f.height > 0 && f.width <= 16384 && f.height <= 16384 && stride > 0 && stride <= 16384 * 8;
        // Formats with extra planes need more than stride * height; four times is enough for all of them.
        const std::size_t bytes = sane ? static_cast<std::size_t>(stride) * static_cast<std::size_t>(f.height) * 4 : 16;
        uint8_t* data = lend(p, bytes, f.metadata);
        std::memset(data, f.fill, bytes);
        v = {};
        v.xres = f.width;
        v.yres = f.height;
        v.FourCC = fourCC;
        v.frame_rate_N = f.rateN;
        v.frame_rate_D = f.rateD;
        v.picture_aspect_ratio = f.aspect.value_or(f.height > 0 ? static_cast<float>(f.width) / static_cast<float>(f.height) : 0);
        v.frame_format_type = static_cast<NDIlib_frame_format_type_e>(f.frameFormatType);
        v.timecode = f.timestamp;
        v.timestamp = f.timestamp;
        v.line_stride_in_bytes = f.stride < 0 ? 0 : stride;
        v.p_data = data;
        v.p_metadata = f.metadata.empty() ? nullptr : loans_[data].metadata.c_str();
        if (f.nullData) {
            loans_.erase(data);
            loans_[nullptr] = {p, nullptr, {}};
            v.p_data = nullptr;
            v.p_metadata = nullptr;
        }
        return NDIlib_frame_type_video;
    }

    NDIlib_frame_type_e lendAudio(NDIlib_recv_instance_t p, NDIlib_audio_frame_v3_t& a) {
        const PendingAudio f = audio_.front();
        audio_.pop_front();
        const bool sane = f.samples > 0 && f.samples <= 1 << 20 && f.channels > 0 && f.channels <= 1000;
        const std::size_t samples = sane ? static_cast<std::size_t>(f.samples) * static_cast<std::size_t>(f.channels) : 0;
        uint8_t* data = lend(p, samples * sizeof(float), {});
        for (std::size_t i = 0; i < samples; ++i) std::memcpy(data + i * sizeof(float), &f.value, sizeof(float));
        a = {};
        a.sample_rate = f.sampleRate;
        a.no_channels = f.channels;
        a.no_samples = f.samples;
        a.FourCC = NDIlib_FourCC_audio_type_FLTP;
        a.p_data = data;
        a.channel_stride_in_bytes = sane ? f.samples * static_cast<int>(sizeof(float)) : 0;
        return NDIlib_frame_type_audio;
    }

    NDIlib_frame_type_e lendMetadata(NDIlib_recv_instance_t p, NDIlib_metadata_frame_t& m) {
        const PendingMetadata f = metadata_.front();
        metadata_.pop_front();
        uint8_t* data = lend(p, f.xml.size() + 1, {});
        std::memcpy(data, f.xml.c_str(), f.xml.size() + 1);
        m = {};
        m.length = f.length;
        m.p_data = reinterpret_cast<char*>(data);
        return NDIlib_frame_type_metadata;
    }

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<std::pair<std::string, std::string>> sources_;
    uint64_t sourcesVersion_ = 1;
    uint64_t statusVersion_ = 1;
    bool connected_ = false, ptz_ = false, broken_ = false, initializeFails_ = false;
    int finderFailures_ = 0, receiverFailures_ = 0, queuedVideo_ = 0;
    int64_t droppedVideo_ = 0, totalVideo_ = 0, totalAudio_ = 0;
    std::string webControl_ = "http://camera.example/";
    std::deque<FakeVideoFrame> video_;
    std::deque<PendingAudio> audio_;
    std::deque<PendingMetadata> metadata_;
    std::map<Finder*, std::unique_ptr<Finder>> finders_;
    std::map<NDIlib_recv_instance_t, std::unique_ptr<Receiver>> receivers_;
    std::multiset<NDIlib_recv_instance_t> capturing_;
    std::map<const void*, Loan> loans_;
    std::set<const char*> strings_;
    std::map<NDIlib_recv_advertiser_instance_t, std::unique_ptr<Advertiser>> advertisers_;
    std::string lastServer_;
    std::string version_ = "NDI SDK FAKE 00:00:00 Jan 1 2026 6.4.0.0";
    int receiversCreated_ = 0, findersCreated_ = 0;
    int64_t captureCalls_ = 0;
    std::vector<std::string> misuse_;
    FakeReceiverSettings last_;
    std::vector<std::string> sent_, connection_, ptzLog_, ptzTargets_;
    std::pair<bool, bool> tally_{false, false};
};

Fake& fake() {
    static Fake* instance = new Fake;  // Never destroyed: outlives any thread still using it at exit.
    return *instance;
}

}  // namespace

FAKE_EXPORT FakeNdi* fake_ndi_control() { return &fake(); }

FAKE_EXPORT bool NDIlib_initialize(void) { return fake().initialize(); }
FAKE_EXPORT void NDIlib_destroy(void) {}
FAKE_EXPORT const char* NDIlib_version(void) { return fake().version(); }
FAKE_EXPORT bool NDIlib_is_supported_CPU(void) { return true; }

FAKE_EXPORT NDIlib_find_instance_t NDIlib_find_create_v2(const NDIlib_find_create_t*) { return fake().findCreate(); }
FAKE_EXPORT void NDIlib_find_destroy(NDIlib_find_instance_t p) { fake().findDestroy(p); }
FAKE_EXPORT const NDIlib_source_t* NDIlib_find_get_current_sources(NDIlib_find_instance_t p, uint32_t* n) {
    return fake().findSources(p, n);
}
FAKE_EXPORT bool NDIlib_find_wait_for_sources(NDIlib_find_instance_t p, uint32_t ms) { return fake().findWait(p, ms); }

FAKE_EXPORT NDIlib_recv_instance_t NDIlib_recv_create_v3(const NDIlib_recv_create_v3_t* s) { return fake().recvCreate(s); }
FAKE_EXPORT void NDIlib_recv_destroy(NDIlib_recv_instance_t p) { fake().recvDestroy(p); }
FAKE_EXPORT NDIlib_recv_advertiser_instance_t NDIlib_recv_advertiser_create(const NDIlib_recv_advertiser_create_t* s) {
    return fake().advertiserCreate(s);
}
FAKE_EXPORT void NDIlib_recv_advertiser_destroy(NDIlib_recv_advertiser_instance_t p) { fake().advertiserDestroy(p); }
FAKE_EXPORT bool NDIlib_recv_advertiser_add_receiver(NDIlib_recv_advertiser_instance_t p, NDIlib_recv_instance_t r, bool, bool, const char*) {
    return fake().advertise(p, r, true);
}
FAKE_EXPORT bool NDIlib_recv_advertiser_del_receiver(NDIlib_recv_advertiser_instance_t p, NDIlib_recv_instance_t r) {
    return fake().advertise(p, r, false);
}
FAKE_EXPORT NDIlib_frame_type_e NDIlib_recv_capture_v3(NDIlib_recv_instance_t p, NDIlib_video_frame_v2_t* v,
                                                       NDIlib_audio_frame_v3_t* a, NDIlib_metadata_frame_t* m, uint32_t ms) {
    return fake().capture(p, v, a, m, ms);
}
FAKE_EXPORT void NDIlib_recv_free_video_v2(NDIlib_recv_instance_t p, const NDIlib_video_frame_v2_t* f) {
    fake().giveBack(p, f->p_data, "video");
}
FAKE_EXPORT void NDIlib_recv_free_audio_v3(NDIlib_recv_instance_t p, const NDIlib_audio_frame_v3_t* f) {
    fake().giveBack(p, f->p_data, "audio");
}
FAKE_EXPORT void NDIlib_recv_free_metadata(NDIlib_recv_instance_t p, const NDIlib_metadata_frame_t* f) {
    fake().giveBack(p, f->p_data, "metadata");
}
FAKE_EXPORT void NDIlib_recv_free_string(NDIlib_recv_instance_t, const char* s) { fake().freeString(s); }
FAKE_EXPORT bool NDIlib_recv_send_metadata(NDIlib_recv_instance_t, const NDIlib_metadata_frame_t* f) {
    fake().sendMetadata(f);
    return true;
}
FAKE_EXPORT void NDIlib_recv_add_connection_metadata(NDIlib_recv_instance_t, const NDIlib_metadata_frame_t* f) {
    fake().addConnectionMetadata(f);
}
FAKE_EXPORT bool NDIlib_recv_set_tally(NDIlib_recv_instance_t, const NDIlib_tally_t* t) {
    fake().setTally(t);
    return true;
}
FAKE_EXPORT void NDIlib_recv_get_performance(NDIlib_recv_instance_t, NDIlib_recv_performance_t* total, NDIlib_recv_performance_t* dropped) {
    fake().performance(total, dropped);
}
FAKE_EXPORT void NDIlib_recv_get_queue(NDIlib_recv_instance_t, NDIlib_recv_queue_t* q) {
    *q = {};
    q->video_frames = fake().queued();
}
FAKE_EXPORT int NDIlib_recv_get_no_connections(NDIlib_recv_instance_t) { return fake().connections(); }
FAKE_EXPORT const char* NDIlib_recv_get_web_control(NDIlib_recv_instance_t) { return fake().webControl(); }

FAKE_EXPORT bool NDIlib_recv_ptz_is_supported(NDIlib_recv_instance_t) { return fake().ptzSupported(); }
FAKE_EXPORT bool NDIlib_recv_ptz_pan_tilt_speed(NDIlib_recv_instance_t p, float x, float y) {
    return fake().ptz(p, "panTilt " + std::to_string(x) + " " + std::to_string(y));
}
FAKE_EXPORT bool NDIlib_recv_ptz_zoom_speed(NDIlib_recv_instance_t p, float x) {
    return fake().ptz(p, "zoom " + std::to_string(x));
}
FAKE_EXPORT bool NDIlib_recv_ptz_focus_speed(NDIlib_recv_instance_t p, float x) {
    return fake().ptz(p, "focus " + std::to_string(x));
}
FAKE_EXPORT bool NDIlib_recv_ptz_auto_focus(NDIlib_recv_instance_t p) { return fake().ptz(p, "autoFocus"); }
FAKE_EXPORT bool NDIlib_recv_ptz_white_balance_auto(NDIlib_recv_instance_t p) { return fake().ptz(p, "autoWhiteBalance"); }
FAKE_EXPORT bool NDIlib_recv_ptz_exposure_auto(NDIlib_recv_instance_t p) { return fake().ptz(p, "autoExposure"); }
FAKE_EXPORT bool NDIlib_recv_ptz_store_preset(NDIlib_recv_instance_t p, int n) {
    return fake().ptz(p, "store " + std::to_string(n));
}
FAKE_EXPORT bool NDIlib_recv_ptz_recall_preset(NDIlib_recv_instance_t p, int n, float speed) {
    return fake().ptz(p, "recall " + std::to_string(n) + " " + std::to_string(speed));
}
