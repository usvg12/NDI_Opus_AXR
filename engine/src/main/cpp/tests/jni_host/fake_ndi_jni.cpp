#include <dlfcn.h>
#include <jni.h>

#include <cstddef>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "tests/fake_ndi/fake_ndi.h"

// Lets tests in Kotlin say what the fake NDI runtime does. See FakeNdi.kt.

namespace {

std::string toString(JNIEnv* env, jbyteArray utf8) {
    std::string text(static_cast<std::size_t>(env->GetArrayLength(utf8)), '\0');
    env->GetByteArrayRegion(utf8, 0, static_cast<jsize>(text.size()), reinterpret_cast<jbyte*>(text.data()));
    return text;
}

std::string obey(FakeNdi& ndi, const std::string& command) {
    std::istringstream words(command);
    std::string verb;
    words >> verb >> std::ws;
    if (verb == "connected" || verb == "ptz") {
        bool yes = false;
        words >> yes;
        verb == "ptz" ? ndi.setPtzSupported(yes) : ndi.setConnected(yes);
    } else if (verb == "sources") {
        std::vector<std::pair<std::string, std::string>> sources;
        for (std::string name; std::getline(words, name, '|');) sources.emplace_back(name, "127.0.0.1:" + std::to_string(5961 + sources.size()));
        ndi.setSources(sources);
    } else if (verb == "video") {
        FakeVideoFrame frame;
        words >> frame.width >> frame.height;
        ndi.pushVideo(frame);
    } else if (verb == "audio") {
        int rate = 0, channels = 0, samples = 0;
        words >> rate >> channels >> samples;
        ndi.pushAudio(rate, channels, samples, 0.1f);
    } else if (verb == "web") {
        std::string address;
        std::getline(words, address);
        ndi.setWebControl(address);
    } else if (verb == "metadata") {
        std::string xml;
        std::getline(words, xml);
        ndi.pushMetadata(xml);
    } else if (verb == "ptzLog") {
        std::string log;
        for (const std::string& entry : ndi.ptzLog()) log += entry + "\n";
        return log;
    } else if (verb == "count") {
        std::string what;
        words >> what;
        return std::to_string(what == "finders" ? ndi.liveFinders() : what == "receivers" ? ndi.liveReceivers() : what == "allFinders" ? ndi.findersCreated() : ndi.receiversCreated());
    } else if (verb == "misuse") {
        std::string log;
        for (const std::string& entry : ndi.misuse()) log += entry + "\n";
        return log;
    } else {
        return "unknown command";
    }
    return {};
}

}  // namespace

/// Every test has its own copy of the runtime, but Java binds this function only once. So it has to be told which one.
extern "C" JNIEXPORT jstring JNICALL Java_io_github_usvg12_lumaport_FakeNdiBridge_tell(JNIEnv* env, jobject, jbyteArray library, jbyteArray command) {
    void* handle = dlopen(toString(env, library).c_str(), RTLD_NOW | RTLD_NOLOAD);
    if (!handle) return env->NewStringUTF("not loaded");
    const auto control = reinterpret_cast<FakeNdiControl>(dlsym(handle, "fake_ndi_control"));
    const std::string answer = obey(*control(), toString(env, command));
    dlclose(handle);
    return env->NewStringUTF(answer.c_str());
}
