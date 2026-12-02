// JNI bridge between the Kotlin shell and the C++ engine core.
#include <jni.h>

#include <algorithm>
#include <memory>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

#include "audio_out.h"
#include "snr/disc.h"
#include "snr/menu_tap.h"
#include "snr/report.h"
#include "snr/segacd.h"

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

// Boot run first (the part that changes from build to build), then the disc report.
// The run loads the boot programs and runs both CPUs for 30 seconds of game time.
std::string fullReport(const snr::Disc* disc, std::string err) {
    if (!disc) return "Could not open the disc: " + err + "\n";
    std::string report;
    if (!snr::describeDisc(*disc, report, err)) return report + "\nError: " + err + "\n";
    snr::SegaCd machine;
    snr::MenuTap menuTap;             // taps on menu rows, turned into Up/Down then A
    if (!machine.loadBootPrograms(*disc, err)) return "Boot failed: " + err + "\n\n" + report;
    return snr::describeRun(machine.run(1800)) + "\n" + report;
}


// Builds a disc from a cue sheet and open descriptors. names[i] is a file's display name in the
// picked folder; fds[i] an open read-only descriptor, which must stay open while the disc is used.
std::unique_ptr<snr::Disc> discFromCue(JNIEnv* env, jstring cueText, jobjectArray names, jintArray fds,
                                       std::string& err) {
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
    return snr::Disc::fromCueText(jstr(env, cueText), resolve, err);
}

// A running game: the disc and the machine.
struct Game {
    std::unique_ptr<snr::Disc> disc;
    snr::SegaCd machine;
    snr::MenuTap menuTap;             // taps on menu rows, turned into Up/Down then A
    uint32_t savedChanges = 0;        // backupRamChanges() when the app last took the saves
    std::unique_ptr<AudioOut> audio;  // declared last: stops before the machine goes away
};
std::string g_lastError;

jlong startGame(std::unique_ptr<snr::Disc> disc, std::string err) {
    if (!disc) { g_lastError = "Could not open the disc: " + err; return 0; }
    auto game = std::make_unique<Game>();
    game->disc = std::move(disc);
    if (!game->machine.loadBootPrograms(*game->disc, err)) { g_lastError = "Could not start: " + err; return 0; }
    game->audio = std::make_unique<AudioOut>(snr::SegaCd::kAudioRate);
    return reinterpret_cast<jlong>(game.release());
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_snatchrunner_NativeCore_inspectDisc(JNIEnv* env, jclass, jstring cueText,
                                                   jobjectArray names, jintArray fds) {
    std::string err;
    auto disc = discFromCue(env, cueText, names, fds, err);
    return env->NewStringUTF(fullReport(disc.get(), err).c_str());
}

// fd is an open read-only descriptor for a .chd image.
extern "C" JNIEXPORT jstring JNICALL
Java_io_github_snatchrunner_NativeCore_inspectChd(JNIEnv* env, jclass, jint fd) {
    std::string err;
    auto disc = snr::Disc::openChd("fd:" + std::to_string(fd), err);
    return env->NewStringUTF(fullReport(disc.get(), err).c_str());
}

extern "C" JNIEXPORT jlong JNICALL
Java_io_github_snatchrunner_NativeCore_openGame(JNIEnv* env, jclass, jstring cueText, jobjectArray names,
                                                jintArray fds) {
    std::string err;
    auto disc = discFromCue(env, cueText, names, fds, err);
    return startGame(std::move(disc), err);
}

extern "C" JNIEXPORT jlong JNICALL
Java_io_github_snatchrunner_NativeCore_openGameChd(JNIEnv*, jclass, jint fd) {
    std::string err;
    auto disc = snr::Disc::openChd("fd:" + std::to_string(fd), err);
    return startGame(std::move(disc), err);
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_snatchrunner_NativeCore_lastError(JNIEnv* env, jclass) {
    return env->NewStringUTF(g_lastError.c_str());
}

// Runs one frame with the given pad buttons and copies the picture (320 x 224 ARGB) into pixels.
// Returns the active width (320 or 256), or 0 once the game has stopped.
extern "C" JNIEXPORT jint JNICALL
Java_io_github_snatchrunner_NativeCore_runFrame(JNIEnv* env, jclass, jlong handle, jint pad, jintArray pixels) {
    auto* game = reinterpret_cast<Game*>(handle);
    if (!game) return 0;
    uint8_t taps = game->menuTap.step(game->machine.framebuffer(), game->machine.frameWidth(),
                                      snr::SegaCd::kScreenHeight, snr::SegaCd::kScreenWidth);
    game->machine.setPad(static_cast<uint8_t>(pad | taps));
    game->machine.runFrame();
    size_t frames = 0;
    const int16_t* sound = game->machine.audio(frames);
    if (frames) game->audio->push(sound, frames);
    constexpr jsize kPixels = snr::SegaCd::kScreenWidth * snr::SegaCd::kScreenHeight;
    if (env->GetArrayLength(pixels) >= kPixels)
        env->SetIntArrayRegion(pixels, 0, kPixels, reinterpret_cast<const jint*>(game->machine.framebuffer()));
    return game->machine.running() ? game->machine.frameWidth() : 0;
}

// A tap on picture pixel (x, y) outside shooting scenes: picks the menu row there (or presses A).
extern "C" JNIEXPORT void JNICALL
Java_io_github_snatchrunner_NativeCore_menuTap(JNIEnv*, jclass, jlong handle, jint x, jint y) {
    auto* game = reinterpret_cast<Game*>(handle);
    if (game) game->menuTap.tap(x, y);
}

// Light gun in port 2: aimed picture pixel, on/off the screen, trigger.
extern "C" JNIEXPORT void JNICALL
Java_io_github_snatchrunner_NativeCore_setGun(JNIEnv*, jclass, jlong handle, jboolean connected, jint x, jint y,
                                              jboolean onScreen, jboolean trigger, jboolean start) {
    auto* game = reinterpret_cast<Game*>(handle);
    if (game) game->machine.setGun(connected, x, y, onScreen, trigger, start);
}

// Save states.
extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_snatchrunner_NativeCore_saveState(JNIEnv* env, jclass, jlong handle) {
    auto* game = reinterpret_cast<Game*>(handle);
    std::vector<uint8_t> bytes;
    if (game) bytes = game->machine.saveState();
    jbyteArray out = env->NewByteArray(jsize(bytes.size()));
    if (out) env->SetByteArrayRegion(out, 0, jsize(bytes.size()), reinterpret_cast<const jbyte*>(bytes.data()));
    return out;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_snatchrunner_NativeCore_loadState(JNIEnv* env, jclass, jlong handle, jbyteArray data) {
    auto* game = reinterpret_cast<Game*>(handle);
    if (!game || !data) return JNI_FALSE;
    std::vector<uint8_t> bytes(static_cast<size_t>(env->GetArrayLength(data)));
    env->GetByteArrayRegion(data, 0, jsize(bytes.size()), reinterpret_cast<jbyte*>(bytes.data()));
    return game->machine.loadState(bytes) ? JNI_TRUE : JNI_FALSE;
}

// True while the game is using the light gun (shooting scenes).
extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_snatchrunner_NativeCore_gunInUse(JNIEnv*, jclass, jlong handle) {
    auto* game = reinterpret_cast<Game*>(handle);
    return game && game->machine.gunInUse() ? JNI_TRUE : JNI_FALSE;
}

// Puts saved backup RAM back (before the first frame). False if the data is not a valid save.
extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_snatchrunner_NativeCore_loadBackupRam(JNIEnv* env, jclass, jlong handle, jbyteArray data) {
    auto* game = reinterpret_cast<Game*>(handle);
    if (!game || !data) return JNI_FALSE;
    std::vector<uint8_t> bytes(static_cast<size_t>(env->GetArrayLength(data)));
    env->GetByteArrayRegion(data, 0, jsize(bytes.size()), reinterpret_cast<jbyte*>(bytes.data()));
    if (!game->machine.loadBackupRam(bytes)) return JNI_FALSE;
    game->savedChanges = game->machine.backupRamChanges();
    return JNI_TRUE;
}

// The backup RAM to save, or null if the game has not changed it since the last call.
extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_github_snatchrunner_NativeCore_takeBackupRam(JNIEnv* env, jclass, jlong handle) {
    auto* game = reinterpret_cast<Game*>(handle);
    if (!game || game->machine.backupRamChanges() == game->savedChanges) return nullptr;
    game->savedChanges = game->machine.backupRamChanges();
    std::vector<uint8_t> bytes = game->machine.saveBackupRam();
    jbyteArray out = env->NewByteArray(jsize(bytes.size()));
    if (out) env->SetByteArrayRegion(out, 0, jsize(bytes.size()), reinterpret_cast<const jbyte*>(bytes.data()));
    return out;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_github_snatchrunner_NativeCore_gameReport(JNIEnv* env, jclass, jlong handle) {
    auto* game = reinterpret_cast<Game*>(handle);
    if (!game) return env->NewStringUTF("");
    return env->NewStringUTF(snr::describeRun(game->machine.report()).c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_snatchrunner_NativeCore_closeGame(JNIEnv*, jclass, jlong handle) {
    delete reinterpret_cast<Game*>(handle);
}
