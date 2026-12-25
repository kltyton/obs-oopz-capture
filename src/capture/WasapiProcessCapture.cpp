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
#include <cmath>
#include <cstring>
#include <vector>

namespace oopz {

namespace {

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::FtmBase;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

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

// Works even if target process is elevated (admin) while OBS is non-admin.
bool IsProcessAlive(uint32_t pid) {
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) {
        DWORD code = 0;
        bool alive = GetExitCodeProcess(h, &code) && (code == STILL_ACTIVE);
        CloseHandle(h);
        return alive;
    }
    // Fallback to snapshot check when OpenProcess is denied
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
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
            pid = FindProcessByName(cfg.desktopProcessName.empty() ? "oopz.exe" : cfg.desktopProcessName);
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
        hub_.SetDesktopWasapiStatus(false, 0, "WASAPI 进程音频激活失败 (需 Win10 19044+ / Win11)");
        return false;
    }

    IAudioClient* audioClient = nullptr;
    hr = handler->WaitAndGetClient(&audioClient, 4000);
    asyncOp->Release();
    if (FAILED(hr) || !audioClient) {
        hub_.SetDesktopWasapiStatus(false, 0, "WASAPI 获取音频客户端失败");
        return false;
    }

    // Per Microsoft ApplicationLoopback sample: use standard WAVEFORMATEX + LOOPBACK | EVENTCALLBACK
    // (Do NOT pass AUTOCONVERTPCM on VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK!)
    bool isFloatFormat = true;
    WAVEFORMATEX wfFloat{};
    wfFloat.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wfFloat.nChannels = 2;
    wfFloat.nSamplesPerSec = kDefaultSampleRate;
    wfFloat.wBitsPerSample = 32;
    wfFloat.nBlockAlign = 8;
    wfFloat.nAvgBytesPerSec = kDefaultSampleRate * 8;
    wfFloat.cbSize = 0;

    HANDLE sampleReadyEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
    hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &wfFloat, nullptr);

    if (FAILED(hr)) {
        // Fallback to 16-bit PCM 48kHz stereo
        isFloatFormat = false;
        WAVEFORMATEX wfPcm{};
        wfPcm.wFormatTag = WAVE_FORMAT_PCM;
        wfPcm.nChannels = 2;
        wfPcm.nSamplesPerSec = kDefaultSampleRate;
        wfPcm.wBitsPerSample = 16;
        wfPcm.nBlockAlign = 4;
        wfPcm.nAvgBytesPerSec = kDefaultSampleRate * 4;
        wfPcm.cbSize = 0;
        hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &wfPcm, nullptr);
    }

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

    std::vector<float> convertBuf;
    uint64_t lastPidCheckNs = NowSteadyNs();

    while (running_.load() && !restartRequested_.load()) {
        DWORD w = WaitForSingleObject(sampleReadyEvent, 50);
        if (w == WAIT_OBJECT_0 || w == WAIT_TIMEOUT) {
            UINT32 packetFrames = 0;
            while (SUCCEEDED(captureClient->GetNextPacketSize(&packetFrames)) && packetFrames > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD bufFlags = 0;
                hr = captureClient->GetBuffer(&data, &frames, &bufFlags, nullptr, nullptr);
                if (FAILED(hr)) break;

                if (frames > 0) {
                    const uint64_t ts = NowSteadyNs();
                    const size_t totalSamples = static_cast<size_t>(frames) * 2;
                    float peak = 0.0f;

                    if ((bufFlags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                        convertBuf.assign(totalSamples, 0.0f);
                    } else if (isFloatFormat) {
                        const auto* fptr = reinterpret_cast<const float*>(data);
                        convertBuf.assign(fptr, fptr + totalSamples);
                        for (float s : convertBuf) {
                            float a = std::fabs(s);
                            if (a > peak) peak = a;
                        }
                    } else {
                        const auto* sptr = reinterpret_cast<const int16_t*>(data);
                        convertBuf.resize(totalSamples);
                        for (size_t i = 0; i < totalSamples; ++i) {
                            float v = static_cast<float>(sptr[i]) / 32768.0f;
                            convertBuf[i] = v;
                            float a = std::fabs(v);
                            if (a > peak) peak = a;
                        }
                    }

                    hub_.ReportDesktopWasapiActivity(frames, peak);
                    if (onAudio_) {
                        onAudio_(convertBuf.data(), frames, ts);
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
