#pragma once

#include <dlfcn.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "core/base/clock.h"
#include "core/ndi/ndi_runtime.h"
#include "tests/fake_ndi/fake_ndi.h"
#include "tests/testing.h"

#ifndef LP_FAKE_NDI_PATH
#error "The build defines where the fake runtime is"
#endif

namespace lptest {

using namespace lp;

/// Loads the fake runtime, and checks when done that the engine used it properly and gave everything back.
struct FakeNdiHarness {
    static constexpr const char* kVersion63 = "NDI SDK LINUX 12:51:52 Apr 13 2026 6.3.2.0";
    static constexpr const char* kVersion64 = "NDI SDK LINUX 10:14:14 Nov 6 2026 6.4.0.2";

    static constexpr int kColorFormatBest444 = 102;  // `best`, and native 4:4:4 besides. New in NDI 6.4.

    explicit FakeNdiHarness(const char* version = kVersion64) {
        void* library = dlopen(LP_FAKE_NDI_PATH, RTLD_NOW);  // The same one that the engine gets below.
        REQUIRE(library != nullptr);
        fake = reinterpret_cast<FakeNdiControl>(dlsym(library, "fake_ndi_control"))();
        fake->reset();
        fake->setVersion(version);
        auto loaded = NdiRuntime::load({LP_FAKE_NDI_PATH});
        REQUIRE(loaded.status == NdiRuntime::LoadStatus::Ok);
        runtime = loaded.runtime;
    }
    ~FakeNdiHarness() {
        CHECK_EQ(fake->outstandingFrames(), 0);
        CHECK_EQ(fake->liveReceivers(), 0);
        CHECK_EQ(fake->liveFinders(), 0);
        CHECK_EQ(fake->liveAdvertisers(), 0);
        for (const std::string& problem : fake->misuse()) lptest::fail(__FILE__, __LINE__, "misuse of NDI: " + problem);
    }
    std::shared_ptr<NdiRuntime> runtime;
    FakeNdi* fake = nullptr;
};

inline bool eventually(const std::function<bool()>& condition, int timeoutMs = 3000) {
    const int64_t deadline = nowNs() + timeoutMs * kNsPerMs;
    while (nowNs() < deadline) {
        if (condition()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return condition();
}

}  // namespace lptest
