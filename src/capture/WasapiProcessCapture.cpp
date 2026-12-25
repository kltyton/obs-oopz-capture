#include "capture/WasapiProcessCapture.h"

#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <wrl/implements.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

namespace oopz {

namespace {

using Microsoft::WRL::FtmBase;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::ClassicCom;

class LoopbackActivationHandler
    : public RuntimeClass<RuntimeClassFlags<ClassicCom>, FtmBase, IActivateAudioInterfaceCompletionHandler> {
public:
    LoopbackActivationHandler() {
        doneEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    ~LoopbackActivationHandler() override {
        if (client_) client_->Release();
        if (doneEvent_) CloseHandle(doneEvent_);
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) override {
        HRESULT hrActivate = E_FAIL;
        IUnknown* unk = nullptr;
        HRESULT hr = op->GetActivateResult(&hrActivate, &unk);
        if (SUCCEEDED(hr) && SUCCEEDED(hrActivate) && unk) {
            hrActivate = unk->QueryInterface(__uuidof(IAudioClient), reinterpret_cast<void**>(&client_));
            unk->Release();
        }
        resultHr_ = SUCCEEDED(hr) ? hrActivate : hr;
        SetEvent(doneEvent_);
        return S_OK;
    }

    HRESULT WaitAndGetClient(IAudioClient** outClient, DWORD timeoutMs = 4000) {
        DWORD w = WaitForSingleObject(doneEvent_, timeoutMs);
        if (w != WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        if (FAILED(resultHr_) || !client_) return FAILED(resultHr_) ? resultHr_ : E_FAIL;
        *outClient = client_;
        client_->AddRef();
        return S_OK;
    }

private:
    HANDLE doneEvent_ = nullptr;
    HRESULT resultHr_ = E_FAIL;
    IAudioClient* client_ = nullptr;
};

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool IsProcessAlive(uint32_t pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return false;
    DWORD r = WaitForSingleObject(h, 0);
    CloseHandle(h);
    return r == WAIT_TIMEOUT;
}

} // namespace

WasapiProcessCapture::WasapiProcessCapture(ConfigManager& config, MemberAudioHub& hub,
                                           AudioCallback onAudio)
    : config_(config), hub_(hub), onAudio_(std::move(onAudio)) {}

WasapiProcessCapture::~WasapiProcessCapture() {
    Stop();
}

void WasapiProcessCapture::Start() {
    if (running_.exchange(true)) return;
    thread_ = std::thread(&WasapiProcessCapture::RunLoop, this);
}

void WasapiProcessCapture::Stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) {
        thread_.join();
    }
}

void WasapiProcessCapture::Restart() {
    restartRequested_.store(true);
}

std::vector<ProcessInfoItem> WasapiProcessCapture::ListRunningProcesses() {
    std::vector<ProcessInfoItem> items;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return items;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == 0) continue;
            ProcessInfoItem item;
            item.pid = pe.th32ProcessID;
            item.name = WideToUtf8(pe.szExeFile);
            items.push_back(std::move(item));
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    std::sort(items.begin(), items.end(), [](const ProcessInfoItem& a, const ProcessInfoItem& b) {
        const std::string la = ToLowerAscii(a.name);
        const std::string lb = ToLowerAscii(b.name);
        const bool aOopz = (la.find("oopz") != std::string::npos);
        const bool bOopz = (lb.find("oopz") != std::string::npos);
        if (aOopz != bOopz) return aOopz;
        if (la != lb) return la < lb;
        return a.pid < b.pid;
    });
    return items;
}

uint32_t WasapiProcessCapture::FindProcessByName(const std::string& processName) {
    if (processName.empty()) return 0;
    const std::string target = ToLowerAscii(processName);
    auto list = ListRunningProcesses();
    for (const auto& p : list) {
        if (ToLowerAscii(p.name) == target) {
            return p.pid;
        }
    }
    return 0;
}

void WasapiProcessCapture::RunLoop() {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    while (running_.load()) {
        restartRequested_.store(false);
        const auto cfg = config_.Get();

        if (cfg.captureMode == CaptureMode::WebOnly) {
            hub_.SetDesktopWasapiStatus(false, 0, "");
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        uint32_t pid = cfg.desktopTargetPid;
        if (pid != 0 && !IsProcessAlive(pid)) {
            pid = 0;
        }
        if (pid == 0) {
            pid = FindProcessByName(cfg.desktopProcessName.empty() ? "Oopz.exe" : cfg.desktopProcessName);
        }

        if (pid == 0) {
            hub_.SetDesktopWasapiStatus(false, 0, "");
            for (int i = 0; i < 15 && running_.load() && !restartRequested_.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }

        CapturePidUntilExit(pid);
        hub_.SetDesktopWasapiStatus(false, 0, "");
        for (int i = 0; i < 10 && running_.load() && !restartRequested_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    if (SUCCEEDED(hrCom)) {
        CoUninitialize();
    }
}

bool WasapiProcessCapture::CapturePidUntilExit(uint32_t pid) {
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

    PROPVARIANT activateParams{};
    activateParams.vt = VT_BLOB;
    activateParams.blob.cbSize = sizeof(params);
    activateParams.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

    auto handler = Microsoft::WRL::Make<LoopbackActivationHandler>();
    IActivateAudioInterfaceAsyncOperation* asyncOp = nullptr;
    HRESULT hr = ActivateAudioInterfaceAsync(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
        __uuidof(IAudioClient),
        &activateParams,
        handler.Get(),
        &asyncOp);

    if (FAILED(hr) || !asyncOp) {
        hub_.SetDesktopWasapiStatus(false, 0, "WASAPI 进程环回激活失败 (需 Win10 19044+ / Win11)");
        return false;
    }

    IAudioClient* audioClient = nullptr;
    hr = handler->WaitAndGetClient(&audioClient, 4000);
    asyncOp->Release();
    if (FAILED(hr) || !audioClient) {
        hub_.SetDesktopWasapiStatus(false, 0, "WASAPI 获取音频客户端失败");
        return false;
    }

    WAVEFORMATEXTENSIBLE wf{};
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = 2;
    wf.Format.nSamplesPerSec = kDefaultSampleRate;
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = 8;
    wf.Format.nAvgBytesPerSec = kDefaultSampleRate * 8;
    wf.Format.cbSize = 22;
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    wf.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

    HANDLE sampleReadyEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const REFERENCE_TIME bufDuration = 200000; // 20ms in 100ns units
    hr = audioClient->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        bufDuration,
        0,
        reinterpret_cast<const WAVEFORMATEX*>(&wf),
        nullptr);

    if (FAILED(hr)) {
        CloseHandle(sampleReadyEvent);
        audioClient->Release();
        hub_.SetDesktopWasapiStatus(false, 0, "WASAPI Initialize 失败");
        return false;
    }

    audioClient->SetEventHandle(sampleReadyEvent);

    IAudioCaptureClient* captureClient = nullptr;
    hr = audioClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&captureClient));
    if (FAILED(hr) || !captureClient) {
        CloseHandle(sampleReadyEvent);
        audioClient->Release();
        return false;
    }

    hr = audioClient->Start();
    if (FAILED(hr)) {
        captureClient->Release();
        CloseHandle(sampleReadyEvent);
        audioClient->Release();
        return false;
    }

    DWORD mmcssTaskIdx = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcssTaskIdx);
    hub_.SetDesktopWasapiStatus(true, pid, "");

    std::vector<float> silentBuf;
    uint64_t lastPidCheckNs = NowSteadyNs();

    while (running_.load() && !restartRequested_.load()) {
        DWORD w = WaitForSingleObject(sampleReadyEvent, 100);
        if (w == WAIT_OBJECT_0 || w == WAIT_TIMEOUT) {
            UINT32 packetFrames = 0;
            while (SUCCEEDED(captureClient->GetNextPacketSize(&packetFrames)) && packetFrames > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                hr = captureClient->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (FAILED(hr)) break;

                if (frames > 0 && onAudio_) {
                    const uint64_t ts = NowSteadyNs();
                    if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                        silentBuf.assign(static_cast<size_t>(frames) * 2, 0.0f);
                        onAudio_(silentBuf.data(), frames, ts);
                    } else {
                        onAudio_(reinterpret_cast<const float*>(data), frames, ts);
                    }
                }
                captureClient->ReleaseBuffer(frames);
            }
        }

        const uint64_t now = NowSteadyNs();
        if (now - lastPidCheckNs > 1'000'000'000ull) {
            lastPidCheckNs = now;
            if (!IsProcessAlive(pid)) {
                break;
            }
        }
    }

    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    audioClient->Stop();
    captureClient->Release();
    CloseHandle(sampleReadyEvent);
    audioClient->Release();
    return true;
}

} // namespace oopz
