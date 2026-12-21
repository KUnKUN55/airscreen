#include "loopback.h"
#include "diagnostics.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace airscreen {
namespace {

std::wstring friendly_name(IMMDevice *dev) {
    ComPtr<IPropertyStore> props;
    std::wstring name;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) {
            name = v.pwszVal;
        }
        PropVariantClear(&v);
    }
    return name;
}

struct ComScope {
    HRESULT hr;
    ComScope() : hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
    }
};

std::string hr_msg(const char *what, HRESULT hr) {
    char buf[96];
    snprintf(buf, sizeof(buf), "%s failed (0x%08lx)", what, (unsigned long) hr);
    return buf;
}

} // namespace

std::vector<LoopbackCapture::Device> LoopbackCapture::list_render_devices() {
    std::vector<Device> out;
    std::thread([&out] {
        ComScope com;
        ComPtr<IMMDeviceEnumerator> en;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) {
            return;
        }
        ComPtr<IMMDeviceCollection> coll;
        if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll))) {
            return;
        }
        UINT n = 0;
        coll->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            ComPtr<IMMDevice> dev;
            LPWSTR id = nullptr;
            if (FAILED(coll->Item(i, &dev)) || FAILED(dev->GetId(&id))) {
                continue;
            }
            out.push_back({id, friendly_name(dev.Get())});
            CoTaskMemFree(id);
        }
    }).join();
    return out;
}

bool LoopbackCapture::start(const std::wstring &device_id, Sink sink) {
    stop();
    sink_ = std::move(sink);
    error_.clear();
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = false;
    run_ = true;
    thread_ = std::thread(&LoopbackCapture::loop, this, device_id, (void *) ready, &ok);
    WaitForSingleObject(ready, 3000);
    CloseHandle(ready);
    if (!ok) {
        stop();
        return false;
    }
    return true;
}

void LoopbackCapture::stop() {
    run_ = false;
    if (thread_.joinable()) {
        thread_.join();
    }
}

std::string LoopbackCapture::error() const {
    return error_;
}

std::wstring LoopbackCapture::device_name() const {
    return name_;
}

void LoopbackCapture::loop(std::wstring device_id, void *ready_event, bool *ok) {
    ComScope com;
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    auto qpc_now_us = [&]() -> int64_t {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return (int64_t) (now.QuadPart / freq.QuadPart * 1000000 +
                          now.QuadPart % freq.QuadPart * 1000000 / freq.QuadPart);
    };

    bool signalled = false;
    auto signal_once = [&](bool success) {
        if (!signalled) {
            signalled = true;
            *ok = success;
            SetEvent((HANDLE) ready_event);
        }
    };

    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Audio", &task);

    while (run_) {
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> capture;

        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
        if (SUCCEEDED(hr)) {
            hr = device_id.empty() ? en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)
                                   : en->GetDevice(device_id.c_str(), &dev);
        }
        if (SUCCEEDED(hr)) {
            name_ = friendly_name(dev.Get());
            hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **) client.GetAddressOf());
        }
        if (SUCCEEDED(hr)) {
            WAVEFORMATEX wf = {};
            wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
            wf.nChannels = kChannels;
            wf.nSamplesPerSec = kRate;
            wf.wBitsPerSample = 32;
            wf.nBlockAlign = (WORD) (kChannels * 4);
            wf.nAvgBytesPerSec = kRate * wf.nBlockAlign;
            // Loopback mode does not support EVENTCALLBACK on older Windows builds; poll at 10ms intervals.
            DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                          AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 500000 /* 50ms */, 0, &wf, nullptr);
            if (SUCCEEDED(hr)) {
                hr = client->GetService(IID_PPV_ARGS(&capture));
            }
            if (SUCCEEDED(hr)) {
                hr = client->Start();
            }
        }
        if (FAILED(hr)) {
            error_ = hr_msg("desktop loopback", hr);
            Diagnostics::instance().log(ErrorSeverity::Warning, "audio", error_);
            signal_once(false);
            if (!signalled) {
                break;
            }
            // Retry every 500ms if recovering from a hot-unplugged output device
            for (int i = 0; i < 5 && run_; ++i) {
                Sleep(100);
            }
            continue;
        }

        signal_once(true);
        Diagnostics::instance().log(ErrorSeverity::Info, "audio", "desktop loopback capturing started");

        std::vector<float> silence;
        bool invalidated = false;
        while (run_) {
            Sleep(10);
            UINT32 packet = 0;
            while (run_ && SUCCEEDED(hr = capture->GetNextPacketSize(&packet)) && packet > 0) {
                BYTE *data = nullptr;
                UINT32 frames = 0;
                DWORD bflags = 0;
                UINT64 qpc_100ns = 0;
                hr = capture->GetBuffer(&data, &frames, &bflags, nullptr, &qpc_100ns);
                if (FAILED(hr)) {
                    break;
                }
                int64_t at_us = (qpc_100ns && !(bflags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR))
                                    ? (int64_t) (qpc_100ns / 10)
                                    : qpc_now_us();
                const float *pcm = reinterpret_cast<const float *>(data);
                if (bflags & AUDCLNT_BUFFERFLAGS_SILENT) {
                    silence.assign((size_t) frames * kChannels, 0.0f);
                    pcm = silence.data();
                }
                if (frames && sink_) {
                    sink_(pcm, (int) frames, at_us);
                }
                capture->ReleaseBuffer(frames);
            }
            if (hr == (HRESULT) 0x88890004 /* AUDCLNT_E_DEVICE_INVALIDATED */) {
                Diagnostics::instance().log(ErrorSeverity::Recoverable, "audio",
                                            "desktop loopback endpoint invalidated; reconnecting");
                invalidated = true;
                break;
            }
            if (FAILED(hr)) {
                error_ = hr_msg("desktop loopback read", hr);
                Diagnostics::instance().log(ErrorSeverity::Warning, "audio", error_);
                break;
            }
        }
        if (client) {
            client->Stop();
        }
        if (!invalidated) {
            break;
        }
    }

    if (mmcss) {
        AvRevertMmThreadCharacteristics(mmcss);
    }
    signal_once(false);
    run_ = false;
}

} // namespace airscreen
