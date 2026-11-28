// JNI bridge between the Kotlin shell and the C++ engine core.
#include <jni.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

#include "snr/disc.h"
#include "snr/report.h"

namespace {

std::string jstr(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out(c);
    env->ReleaseStringUTFChars(s, c);
    return out;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

}  // namespace

// names[i] is a file's display name in the picked folder; fds[i] an open read-only descriptor.
extern "C" JNIEXPORT jstring JNICALL
Java_io_github_snatchrunner_NativeCore_inspectDisc(JNIEnv* env, jclass, jstring cueText,
                                                   jobjectArray names, jintArray fds) {
    std::vector<std::pair<std::string, std::string>> files;  // lower-case name -> "fd:N"
    jsize n = env->GetArrayLength(names);
    std::vector<jint> fdv(static_cast<size_t>(n));
    env->GetIntArrayRegion(fds, 0, n, fdv.data());
    for (jsize i = 0; i < n; ++i) {
        auto name = static_cast<jstring>(env->GetObjectArrayElement(names, i));
        files.emplace_back(lower(jstr(env, name)), "fd:" + std::to_string(fdv[size_t(i)]));
        env->DeleteLocalRef(name);
    }
    auto resolve = [&](const std::string& cueName) {
        std::string want = lower(cueName);
        auto slash = want.find_last_of("/\\");
        if (slash != std::string::npos) want = want.substr(slash + 1);
        for (auto& f : files) if (f.first == want) return f.second;
        return std::string();
    };

    std::string err, report;
    auto disc = snr::Disc::fromCueText(jstr(env, cueText), resolve, err);
    if (!disc) report = "Could not open the disc: " + err + "\n";
    else if (!snr::describeDisc(*disc, report, err)) report += "\nError: " + err + "\n";
    return env->NewStringUTF(report.c_str());
}

// fd is an open read-only descriptor for a .chd image.
extern "C" JNIEXPORT jstring JNICALL
Java_io_github_snatchrunner_NativeCore_inspectChd(JNIEnv* env, jclass, jint fd) {
    std::string err, report;
    auto disc = snr::Disc::openChd("fd:" + std::to_string(fd), err);
    if (!disc) report = "Could not open the disc: " + err + "\n";
    else if (!snr::describeDisc(*disc, report, err)) report += "\nError: " + err + "\n";
    return env->NewStringUTF(report.c_str());
}
