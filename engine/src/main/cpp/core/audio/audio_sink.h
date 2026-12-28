#pragma once

#include <cstdint>
#include <string>

namespace lp {

/// A running audio output. It plays for as long as it exists.
class AudioSink {
public:
    virtual ~AudioSink() = default;

    struct Stats {
        bool running = false;
        double latencyMs = -1;  ///< From handing over a sample to hearing it; -1 while unknown.
        int64_t underruns = 0;
        std::string path;       ///< Which route through the system the sound takes, for diagnostics.
    };
    virtual Stats stats() = 0;
};

}  // namespace lp
