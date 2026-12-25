#include "capture/WasapiMicCapture.h"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace oopz {

WasapiMicCapture::WasapiMicCapture(ConfigManager& config, MemberAudioHub& hub)
    : config_(config), hub_(hub) {}

WasapiMicCapture::~WasapiMicCapture() {
    Stop();
}

void WasapiMicCapture::Start() {
    if (running_.exchange(true)) return;
    thread_ = std::thread(&WasapiMicCapture::RunLoop, this);
}

void WasapiMicCapture::Stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) {
        thread_.join();
    }
    active_.store(false);
}

void WasapiMicCapture::RunLoop() {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    while (running_.load()) {
        CaptureDefaultMicLoop();
        active_.store(false);
        for (int i = 0; i < 15 && running_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    if (SUCCEEDED(hrCom)) {
        CoUninitialize();
    }
}

bool WasapiMicCapture::CaptureDefaultMicLoop() {
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || !enumerator) return false;

    IMMDevice* device = nullptr;
    hr = enumerator->GetDefaultAudioEndpoint(eCapture, eCommunications, &device);
    if (FAILED(hr) || !device) {
        hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
    }
    enumerator->Release();
    if (FAILED(hr) || !device) return false;

    IAudioClient* audioClient = nullptr;
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&audioClient));
    device->Release();
    if (FAILED(hr) || !audioClient) return false;

    WAVEFORMATEX* mixFmt = nullptr;
    hr = audioClient->GetMixFormat(&mixFmt);
    if (FAILED(hr) || !mixFmt) {
        audioClient->Release();
        return false;
    }

    const uint32_t inRate = mixFmt->nSamplesPerSec;
    const uint16_t inCh = mixFmt->nChannels;
    const uint16_t inBits = mixFmt->wBitsPerSample;
    bool isFloat = (mixFmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
    if (mixFmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFmt->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mixFmt);
        isFloat = (ext->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
    }

    HANDLE readyEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                 200000, 0, mixFmt, nullptr);
    CoTaskMemFree(mixFmt);
    if (FAILED(hr)) {
        CloseHandle(readyEvent);
        audioClient->Release();
        return false;
    }

    audioClient->SetEventHandle(readyEvent);

    IAudioCaptureClient* captureClient = nullptr;
    hr = audioClient->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&captureClient));
    if (FAILED(hr) || !captureClient) {
        CloseHandle(readyEvent);
        audioClient->Release();
        return false;
    }

    hr = audioClient->Start();
    if (FAILED(hr)) {
        captureClient->Release();
        CloseHandle(readyEvent);
        audioClient->Release();
        return false;
    }

    DWORD mmcssIdx = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcssIdx);
    active_.store(true);

    std::vector<float> monoIn;
    std::vector<float> stereo48k;

    while (running_.load()) {
        DWORD w = WaitForSingleObject(readyEvent, 80);
        if (w != WAIT_OBJECT_0 && w != WAIT_TIMEOUT) break;

        UINT32 pktFrames = 0;
        while (SUCCEEDED(captureClient->GetNextPacketSize(&pktFrames)) && pktFrames > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            hr = captureClient->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) {
                pktFrames = 0;
                break;
            }

            if (frames > 0) {
                monoIn.resize(frames);
                if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                    std::fill(monoIn.begin(), monoIn.end(), 0.0f);
                } else if (isFloat && inBits == 32) {
                    const auto* f = reinterpret_cast<const float*>(data);
                    for (UINT32 i = 0; i < frames; ++i) {
                        float sum = 0.0f;
                        for (uint16_t c = 0; c < inCh; ++c) sum += f[i * inCh + c];
                        monoIn[i] = sum / static_cast<float>(std::max<uint16_t>(1, inCh));
                    }
                } else if (inBits == 16) {
                    const auto* s = reinterpret_cast<const int16_t*>(data);
                    for (UINT32 i = 0; i < frames; ++i) {
                        float sum = 0.0f;
                        for (uint16_t c = 0; c < inCh; ++c) sum += static_cast<float>(s[i * inCh + c]) / 32768.0f;
                        monoIn[i] = sum / static_cast<float>(std::max<uint16_t>(1, inCh));
                    }
                } else {
                    std::fill(monoIn.begin(), monoIn.end(), 0.0f);
                }

                // Linear resample to 48kHz stereo
                const double ratio = static_cast<double>(kDefaultSampleRate) / static_cast<double>(std::max<uint32_t>(8000, inRate));
                const uint32_t outFrames = std::max<uint32_t>(1, static_cast<uint32_t>(std::llround(frames * ratio)));
                stereo48k.resize(static_cast<size_t>(outFrames) * 2);
                for (uint32_t i = 0; i < outFrames; ++i) {
                    const double srcPos = static_cast<double>(i) / ratio;
                    const uint32_t i0 = std::min<uint32_t>(static_cast<uint32_t>(srcPos), frames - 1);
                    const uint32_t i1 = std::min<uint32_t>(i0 + 1, frames - 1);
                    const float frac = static_cast<float>(srcPos - i0);
                    const float v = monoIn[i0] * (1.0f - frac) + monoIn[i1] * frac;
                    stereo48k[i * 2] = v;
                    stereo48k[i * 2 + 1] = v;
                }

                hub_.PushSelfMicAudio48kStereo(stereo48k.data(), outFrames, NowSteadyNs());
            }

            captureClient->ReleaseBuffer(frames);
            if (FAILED(hr)) break;
        }
        if (FAILED(hr)) break;
    }

    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    audioClient->Stop();
    captureClient->Release();
    CloseHandle(readyEvent);
    audioClient->Release();
    return true;
}

} // namespace oopz
