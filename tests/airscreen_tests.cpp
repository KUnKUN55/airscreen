#include "audio_mixer.h"
#include "device_manager.h"
#include "diagnostics.h"
#include "network_monitor.h"
#include "recorder.h"
#include "scene.h"
#include "settings.h"
#include "streamer.h"
#include "update.h"
#include "usb_transport.h"

#include <windows.h>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace airscreen;

namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(cond)                                                                                    \
    do {                                                                                               \
        if (!(cond)) {                                                                                 \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond);                          \
            ++g_failed;                                                                                \
            return;                                                                                    \
        }                                                                                              \
    } while (0)

void run_test(const char *name, void (*fn)()) {
    int before = g_failed;
    fn();
    if (g_failed == before) {
        ++g_passed;
        printf("  [PASS] %s\n", name);
    } else {
        printf("  [FAIL] %s\n", name);
    }
}

std::string temp_file(const char *suffix) {
    char tmp[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, tmp);
    return std::string(tmp) + "airscreen_test_" + std::to_string(GetCurrentProcessId()) + "_" + suffix;
}

void test_settings_migration_and_atomic_save() {
    // 1. v1.4.1 legacy file migration
    std::string legacy_path = temp_file("v1.ini");
    {
        std::ofstream out(legacy_path, std::ios::trunc);
        out << "[AirScreen]\n";
        out << "Name=ClassroomPC\n";
        out << "DarkMode=1\n";
        out << "Transition=1\n";
        out << "CanvasHeight=2160\n";
        out << "RequirePin=1\n";
    }
    Settings migrated = load_settings(legacy_path);
    CHECK(migrated.name == "ClassroomPC");
    CHECK(migrated.theme_mode == 1);      // DarkMode=1 migrated safely
    CHECK(migrated.transition_kind == 0); // Transition=1 (cut) migrated safely
    CHECK(migrated.canvas_h == 2160);
    CHECK(migrated.require_pin == true);
    CHECK(migrated.schema_version == Settings::kCurrentSchemaVersion);

    // 2. v2 atomic save + round-trip
    migrated.quality_profile = 3;
    migrated.network_mode = 2;
    migrated.power_mode = 2;
    migrated.rec_format = 1;
    migrated.rec_codec = 1;
    migrated.stream_url = "rtmps://live.example.com/app";
    migrated.stream_bitrate_kbps = 8500;
    migrated.update_channel = 1;
    migrated.update_policy = 2;
    CHECK(save_settings(migrated, legacy_path));

    Settings reloaded = load_settings(legacy_path);
    CHECK(reloaded.quality_profile == 3);
    CHECK(reloaded.network_mode == 2);
    CHECK(reloaded.power_mode == 2);
    CHECK(reloaded.rec_format == 1);
    CHECK(reloaded.rec_codec == 1);
    CHECK(reloaded.stream_url == "rtmps://live.example.com/app");
    CHECK(reloaded.stream_bitrate_kbps == 8500);
    CHECK(reloaded.update_channel == 1);
    CHECK(reloaded.update_policy == 2);

    DeleteFileA(legacy_path.c_str());
    DeleteFileA((legacy_path + ".bak").c_str());
}

void test_path_and_media_security() {
    CHECK(is_safe_file_path(L"D:\\Recordings\\คณิตศาสตร์ - บทที่ 1.mp4"));
    CHECK(!is_safe_file_path(L""));
    CHECK(!is_safe_file_path(L"C:\\Users\\test\\..\\Windows\\system32\\evil.mp4"));
    CHECK(!is_safe_file_path(L"../secret.ini"));
    CHECK(!is_safe_file_path(L"C:\\temp\\CON.mp4"));
    CHECK(!is_safe_file_path(L"C:\\temp\\NUL"));
    CHECK(!is_safe_file_path(L"C:\\temp\\COM1.txt"));

    CHECK(is_safe_media_extension(L"C:\\Slides\\logo.png"));
    CHECK(is_safe_media_extension(L"C:\\Music\\intro.MP3"));
    CHECK(is_safe_media_extension(L"C:\\Clips\\lecture.mkv"));
    CHECK(!is_safe_media_extension(L"C:\\Temp\\payload.exe"));
    CHECK(!is_safe_media_extension(L"C:\\Temp\\script.ps1"));
    CHECK(!is_safe_media_extension(L"C:\\Temp\\..\\image.png"));
}

void test_update_security() {
    CHECK(version_newer("2.0.0", "1.4.1"));
    CHECK(version_newer("v2.0.1", "2.0.0"));
    CHECK(!version_newer("2.0.0", "2.0.0"));
    CHECK(!version_newer("1.4.1", "2.0.0")); // downgrade rejected

    CHECK(is_valid_version_string("2.0.0"));
    CHECK(is_valid_version_string("1.4.1"));
    CHECK(!is_valid_version_string(""));
    CHECK(!is_valid_version_string("2.0.0/../evil"));
    CHECK(!is_valid_version_string("2..0"));
    CHECK(!is_valid_version_string("v2.0.0"));

    CHECK(is_trusted_release_url("https://github.com/KUnKUN55/airscreen/releases/tag/v2.0.0"));
    CHECK(!is_trusted_release_url("https://evil.example.com/KUnKUN55/airscreen/releases/v2.0.0"));
    CHECK(!is_trusted_release_url("http://github.com/KUnKUN55/airscreen/releases/latest"));

    std::string valid_hash = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    std::string sums = valid_hash + "  AirScreen-Setup-2.0.0.exe\n"
                       "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789  other.exe\n";
    CHECK(parse_sha256_entry(sums, "AirScreen-Setup-2.0.0.exe") == valid_hash);
    CHECK(parse_sha256_entry(sums, "other.exe") ==
          "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");
    CHECK(parse_sha256_entry(sums, "missing.exe").empty());
    CHECK(parse_sha256_entry("notahash  AirScreen-Setup-2.0.0.exe\n", "AirScreen-Setup-2.0.0.exe").empty());
}

void test_audio_mixer_dsp_and_meters() {
    AudioMixer mixer;

    // 1. Normal signal + metering
    std::vector<float> buf(960 * 2, 0.5f);
    CHECK(mixer.process_channel(MixerChannelId::Mic, buf.data(), 960));
    auto m = mixer.meter(MixerChannelId::Mic);
    CHECK(m.active);
    CHECK(m.peak_db_l > -10.0f && m.peak_db_l < -4.0f);
    CHECK(!m.clipping);

    // 2. Mute zeros signal after ramp
    mixer.set_mute(MixerChannelId::Mic, true);
    std::vector<float> mute_buf(4800 * 2, 0.5f);
    mixer.process_channel(MixerChannelId::Mic, mute_buf.data(), 4800);
    CHECK(std::fabs(mute_buf.back()) < 0.001f);
    mixer.set_mute(MixerChannelId::Mic, false);

    // 3. Solo isolates IPad and silences Mic
    mixer.set_solo(MixerChannelId::IPad, true);
    std::vector<float> mic_solo(4800 * 2, 0.4f);
    mixer.process_channel(MixerChannelId::Mic, mic_solo.data(), 4800);
    CHECK(std::fabs(mic_solo.back()) < 0.001f);
    mixer.set_solo(MixerChannelId::IPad, false);

    // 4. Brickwall limiter clamps overdrive and flags clipping
    mixer.set_volume(MixerChannelId::IPad, 2.0f);
    std::vector<float> hot(2048 * 2, 0.9f);
    mixer.process_channel(MixerChannelId::IPad, hot.data(), 2048);
    CHECK(hot.back() <= 0.96f);
    CHECK(mixer.meter(MixerChannelId::IPad).clipping);

    // 5. Noise Gate attenuates tiny floor noise
    ChannelEffects fx;
    fx.gate_enabled = true;
    fx.gate_threshold_db = -30.0f;
    fx.limiter_enabled = true;
    mixer.set_effects(MixerChannelId::Desktop, fx);
    std::vector<float> quiet(9600 * 2, 0.002f); // ~-54 dBFS
    mixer.process_channel(MixerChannelId::Desktop, quiet.data(), 9600);
    CHECK(std::fabs(quiet.back()) < 0.0005f);

    // 6. Soft-clip mix_add never exceeds [-1, +1]
    float dst[4] = {0.8f, -0.8f, 0.9f, -0.9f};
    float src[4] = {0.8f, -0.8f, 0.9f, -0.9f};
    AudioMixer::mix_add(dst, src, 2);
    for (float v : dst) {
        CHECK(v <= 1.0f && v >= -1.0f);
    }
}

void test_network_adaptation_manager() {
    NetworkAdaptationManager net;
    net.set_mode(NetworkMode::AdaptiveQuality);
    int64_t t = 1000000;
    // Steady 60fps packets (~16667 us apart)
    for (int i = 0; i < 60; ++i) {
        net.on_video_packet(12000, t + i * 16667, t + i * 16667);
    }
    NetworkStats steady = net.stats(t + 60 * 16667);
    CHECK(steady.quality == ConnectionQuality::Excellent);
    CHECK(steady.jitter_ms < 2.0);
    CHECK(steady.bitrate_kbps > 1000.0);
    CHECK(steady.recommended_audio_target_ms <= 60);

    // Inject severe jitter + stall
    int64_t base = t + 60 * 16667;
    net.on_video_packet(12000, base + 420000, base + 16667);
    NetworkStats poor = net.stats(base + 420000);
    CHECK(poor.quality == ConnectionQuality::Poor);
    CHECK(poor.stall_count >= 1);

    // LowLatency mode overrides buffer to minimum
    net.set_mode(NetworkMode::LowLatency);
    NetworkStats ll = net.stats(base + 420000);
    CHECK(ll.recommended_audio_target_ms == 40);
    CHECK(ll.recommended_video_cushion_us == 0);
}

void test_device_manager_security_and_isolation() {
    DeviceManager dm;
    // Regression: TCP conn_init arrives before RTSP SETUP (empty id/name) and must NOT block the real device!
    dm.on_airplay_connected("", "", "");
    CHECK(dm.authorize_device("dev-A", "iPhone16,1", "Alice iPhone"));
    dm.on_airplay_connected("dev-A", "iPhone16,1", "Alice iPhone");
    dm.on_airplay_streaming("dev-A", 1920, 1080, 60.0, true, ConnectionQuality::Excellent);

    // Concurrent duplicate AirPlay takeover must be rejected while dev-A is active
    CHECK(!dm.authorize_device("dev-B", "iPad14,1", "Bob iPad"));

    // USB device exists alongside AirPlay in isolation
    UsbDiagnostics ud;
    UsbDeviceInfo ui;
    ui.udid = "00008110-TEST";
    ui.name = "iPad (USB)";
    ui.product_id = 0x12AB;
    ud.devices.push_back(ui);
    dm.update_usb_devices(ud);
    CHECK(dm.list_devices().size() == 2);

    // Disconnecting AirPlay must NOT drop the isolated USB device
    dm.on_airplay_disconnected("dev-A");
    CHECK(!dm.has_active_session());
    CHECK(dm.list_devices().size() == 2);

    // Explicit blocklist enforcement
    dm.set_trust("dev-B", DeviceTrust::Blocked);
    CHECK(!dm.authorize_device("dev-B", "iPad14,1", "Bob iPad"));

    // Strict trust mode
    dm.set_strict_trust(true);
    CHECK(!dm.authorize_device("dev-C", "iPhone15,2", "Unknown Phone"));
    dm.set_trust("dev-C", DeviceTrust::Trusted);
    CHECK(dm.authorize_device("dev-C", "iPhone15,2", "Unknown Phone"));

    // Trust store persistence round-trip
    std::string tpath = temp_file("trust.ini");
    CHECK(dm.save_trust_store(tpath));
    DeviceManager dm2;
    dm2.load_trust_store(tpath);
    CHECK(dm2.trust_of("dev-B") == DeviceTrust::Blocked);
    CHECK(dm2.trust_of("dev-C") == DeviceTrust::Trusted);
    DeleteFileA(tpath.c_str());
}

void test_streamer_validation_and_redaction() {
    std::string err;
    CHECK(Streamer::validate_url("rtmp://a.rtmp.youtube.com/live2", &err));
    CHECK(Streamer::validate_url("rtmps://live-api-s.facebook.com:443/rtmp/", &err));
    CHECK(Streamer::validate_url("srt://127.0.0.1:9000?mode=caller", &err));
    CHECK(!Streamer::validate_url("whip://example.com/whip", &err));
    CHECK(!Streamer::validate_url("http://example.com/stream", &err));
    CHECK(!Streamer::validate_url("", &err));

    CHECK(Streamer::redact_url("rtmps://live.example.com/app/secret-stream-key-123") ==
          "rtmps://live.example.com/app/****");
    CHECK(Streamer::redact_url("srt://127.0.0.1:9000?passphrase=topsecret") == "srt://127.0.0.1:9000?***");
}

void test_usb_and_encoder_probes() {
    CHECK(UsbTransport::is_apple_ios_pid(0x12A8));
    CHECK(UsbTransport::is_apple_ios_pid(0x12AB));
    CHECK(!UsbTransport::is_apple_ios_pid(0x024F)); // Apple keyboard

    UsbDiagnostics ud = UsbTransport::probe();
    CHECK(!ud.summary.empty());

    auto encs = Recorder::probe_encoders();
    CHECK(!encs.empty());
    bool found_x264 = false;
    for (const auto &e : encs) {
        if (e.name == "libx264" && e.available) {
            found_x264 = true;
        }
    }
    CHECK(found_x264);
}

void test_scene_crop_and_backward_compat() {
    Settings legacy;
    Profile p = default_profile(L"TestProfile", legacy);
    CHECK(!p.scenes.empty());
    std::string plain = scenes_text(p.scenes);
    CHECK(plain.find("Crop=") == std::string::npos);
    CHECK(plain.find("Rotation=") == std::string::npos);

    p.scenes[0].layers[0].crop_l = 0.1f;
    p.scenes[0].layers[0].rotation = 90.0f;
    std::string modified = scenes_text(p.scenes);
    CHECK(modified.find("Crop=") != std::string::npos);
    CHECK(modified.find("Rotation=") != std::string::npos);
}

void test_diagnostics_concurrency_stress() {
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([t] {
            for (int i = 0; i < 125; ++i) {
                Diagnostics::instance().log(ErrorSeverity::Info, "stress",
                                            "thread=" + std::to_string(t) + " iter=" + std::to_string(i));
            }
        });
    }
    for (auto &th : threads) {
        th.join();
    }
    auto recent = Diagnostics::instance().recent_entries(300);
    CHECK(recent.size() <= 256);
    CHECK(!recent.empty());
}

} // namespace

int main() {
    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    printf("Running KunkunIce AirScreen v2.0.0 Test Suite...\n");
    run_test("Settings v1->v2 migration & atomic save", test_settings_migration_and_atomic_save);
    run_test("File path & media extension security", test_path_and_media_security);
    run_test("Update semver, URL & SHA-256 verification", test_update_security);
    run_test("AudioMixer DSP, metering & clipping protection", test_audio_mixer_dsp_and_meters);
    run_test("NetworkAdaptationManager jitter & quality tiers", test_network_adaptation_manager);
    run_test("DeviceManager trust store & session isolation", test_device_manager_security_and_isolation);
    run_test("Streamer URL validation & key redaction", test_streamer_validation_and_redaction);
    run_test("USB diagnostics & FFmpeg encoder capability probes", test_usb_and_encoder_probes);
    run_test("Scene backward compatibility & crop/rotation serialization", test_scene_crop_and_backward_compat);
    run_test("Diagnostics multi-thread concurrency stress (500 logs)", test_diagnostics_concurrency_stress);

    printf("\nSummary: %d passed, %d failed\n", g_passed, g_failed);
    WSACleanup();
    return g_failed == 0 ? 0 : 1;
}
