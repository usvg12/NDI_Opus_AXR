#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// A stand-in for the NDI runtime, built as its own shared library so the engine loads it exactly the way it
// loads the real one. Tests script what it does and it keeps the books: every frame it hands out has to come
// back, to the right receiver, once.

struct FakeVideoFrame {
    int width = 64;
    int height = 36;
    uint32_t fourCC = 0;       ///< 0 means UYVY.
    int stride = 0;            ///< 0 means width * 2; -1 means to say 0.
    int frameFormatType = 1;   ///< Progressive.
    int rateN = 60, rateD = 1;
    int64_t timestamp = 0;
    std::string metadata;
    bool nullData = false;
    uint8_t fill = 0x80;
    std::optional<float> aspect;  ///< Of the picture. That of the pixels if it is not set.
};

struct FakeReceiverSettings {
    std::string sourceName, sourceUrl, receiverName;
    int colorFormat = 0;
    int bandwidth = 0;
    bool allowFields = false;
};

class FakeNdi {
public:
    virtual ~FakeNdi() = default;

    virtual void reset() = 0;

    /// What NDIlib_version() answers. The engine asks once, when it loads the library.
    virtual void setVersion(const std::string& text) = 0;

    // What the network looks like.
    virtual void setSources(std::vector<std::pair<std::string, std::string>> nameAndUrl) = 0;
    virtual void setConnected(bool connected) = 0;
    virtual void setPtzSupported(bool supported) = 0;
    virtual void setWebControl(const std::string& address) = 0;  ///< Empty if there is none.
    virtual void setBroken(bool broken) = 0;  ///< Captures return the error frame type immediately.
    virtual void failNextFinders(int count) = 0;
    virtual void failNextReceivers(int count) = 0;
    virtual void failInitialize(bool fail) = 0;
    virtual void setDropped(int64_t video) = 0;
    virtual void setQueued(int video) = 0;

    // What the current receivers are sent. Queues are per process, not per receiver, like a single sender.
    virtual void pushVideo(const FakeVideoFrame& frame) = 0;
    virtual void pushAudio(int sampleRate, int channels, int samples, float value) = 0;
    virtual void pushMetadata(const std::string& xml, int declaredLength = -1) = 0;

    // The books.
    virtual int outstandingFrames() const = 0;   ///< Handed out and not yet returned.
    virtual int liveReceivers() const = 0;
    virtual int liveFinders() const = 0;
    virtual int liveAdvertisers() const = 0;
    virtual int advertisedReceivers() const = 0;
    virtual std::string lastDiscoveryServer() const = 0;  ///< The one an advertiser was last created for.
    virtual int receiversCreated() const = 0;
    virtual int findersCreated() const = 0;
    virtual int64_t captureCalls() const = 0;
    virtual int pendingVideo() const = 0;
    virtual int pendingAudio() const = 0;
    virtual std::vector<std::string> misuse() const = 0;  ///< Descriptions of anything done wrong.
    virtual FakeReceiverSettings lastReceiver() const = 0;
    virtual std::vector<std::string> sentMetadata() const = 0;
    virtual std::vector<std::string> connectionMetadata() const = 0;
    virtual std::pair<bool, bool> tally() const = 0;
    virtual std::vector<std::string> ptzLog() const = 0;
    /// Names of the sources that the entries of ptzLog() went to.
    virtual std::vector<std::string> ptzTargets() const = 0;
};

/// Exported by the library as `fake_ndi_control`.
using FakeNdiControl = FakeNdi* (*)();
