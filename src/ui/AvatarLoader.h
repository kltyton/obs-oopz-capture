#pragma once

#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QString>
#include <QHash>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace oopz {

// Loads member avatars from either local files (OOPZ desktop cache) or HTTPS URLs
// via Windows native WinHTTP (does not require Qt TLS plugins in OBS).
class AvatarLoader : public QObject {
    Q_OBJECT
public:
    explicit AvatarLoader(QObject* parent = nullptr);
    ~AvatarLoader() override;

    // Returns cached pixmap if ready, otherwise triggers async load and returns null pixmap.
    QPixmap GetOrRequest(const QString& source);

signals:
    void AvatarReady(const QString& source);

private:
    void WorkerLoop();
    static bool FetchUrlBytes(const QString& url, std::vector<uint8_t>& outBytes);

    QHash<QString, QPixmap> cache_;
    QSet<QString> pending_;
    QSet<QString> failed_;

    std::mutex queueMutex_;
    std::condition_variable queueCv_;
    std::deque<QString> queue_;
    std::atomic<bool> stop_{false};
    std::thread worker_;
};

} // namespace oopz
