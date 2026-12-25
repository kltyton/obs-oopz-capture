#include "ui/AvatarLoader.h"

#include <QFileInfo>
#include <QImage>
#include <QMetaObject>

#include <windows.h>
#include <winhttp.h>

#include <vector>

namespace oopz {

AvatarLoader::AvatarLoader(QObject* parent) : QObject(parent) {
    worker_ = std::thread(&AvatarLoader::WorkerLoop, this);
}

AvatarLoader::~AvatarLoader() {
    stop_.store(true);
    queueCv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

QPixmap AvatarLoader::GetOrRequest(const QString& source) {
    const QString key = source.trimmed();
    if (key.isEmpty()) return {};

    auto it = cache_.find(key);
    if (it != cache_.end()) return it.value();
    if (failed_.contains(key) || pending_.contains(key)) return {};

    // Fast path for local files (OOPZ desktop overlay cache)
    if (!key.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) &&
        !key.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive)) {
        if (QFileInfo::exists(key)) {
            QPixmap pm;
            if (pm.load(key) && !pm.isNull()) {
                QPixmap scaled = pm.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                cache_.insert(key, scaled);
                return scaled;
            }
        }
        failed_.insert(key);
        return {};
    }

    // Async WinHTTP download for remote HTTPS avatar URLs
    pending_.insert(key);
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        queue_.push_back(key);
    }
    queueCv_.notify_one();
    return {};
}

bool AvatarLoader::FetchUrlBytes(const QString& url, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    const std::wstring wurl = url.toStdWString();

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        return false;
    }

    HINTERNET hSession = WinHttpOpen(
        L"OBS-OOPZ-Capture/1.1",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) return false;

    WinHttpSetTimeouts(hSession, 4000, 4000, 5000, 8000);

    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect, L"GET", pathBuf, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

        if (statusCode >= 200 && statusCode < 300) {
            constexpr size_t kMaxAvatarBytes = 4 * 1024 * 1024;
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                if (outBytes.size() + avail > kMaxAvatarBytes) {
                    outBytes.clear();
                    break;
                }
                const size_t oldSz = outBytes.size();
                outBytes.resize(oldSz + avail);
                DWORD readBytes = 0;
                if (!WinHttpReadData(hRequest, outBytes.data() + oldSz, avail, &readBytes)) {
                    outBytes.clear();
                    break;
                }
                outBytes.resize(oldSz + readBytes);
            }
            ok = !outBytes.empty();
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

void AvatarLoader::WorkerLoop() {
    while (!stop_.load()) {
        QString url;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, [this]() { return stop_.load() || !queue_.empty(); });
            if (stop_.load()) break;
            url = queue_.front();
            queue_.pop_front();
        }

        std::vector<uint8_t> bytes;
        QImage img;
        if (FetchUrlBytes(url, bytes)) {
            if (img.loadFromData(bytes.data(), static_cast<int>(bytes.size()))) {
                img = img.scaled(96, 96, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            }
        }

        if (stop_.load()) break;

        QMetaObject::invokeMethod(
            this,
            [this, url, img]() {
                pending_.remove(url);
                if (!img.isNull()) {
                    cache_.insert(url, QPixmap::fromImage(img));
                    emit AvatarReady(url);
                } else {
                    failed_.insert(url);
                }
            },
            Qt::QueuedConnection);
    }
}

} // namespace oopz
