#pragma once

#include "core/Types.h"
#include "ui/AvatarLoader.h"

#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QPixmap>
#include <QString>
#include <QWidget>

namespace oopz {

// Circular avatar with OOPZ-style green speaking ring & red muted dot
class CircularAvatarWidget : public QWidget {
    Q_OBJECT
public:
    explicit CircularAvatarWidget(QWidget* parent = nullptr);

    void SetData(const QPixmap& pixmap, const QString& fallbackInitial, bool talking, bool muted);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QPixmap pixmap_;
    qint64 pixmapKey_ = 0;
    QString initial_;
    bool talking_ = false;
    bool muted_ = false;
};

// Sleek slim volume level bar
class MiniLevelBar : public QWidget {
    Q_OBJECT
public:
    explicit MiniLevelBar(QWidget* parent = nullptr);
    void SetLevel(float level01, bool talking, bool muted);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    float level_ = 0.0f;
    bool talking_ = false;
    bool muted_ = false;
};

class MicMuteButton : public QPushButton {
    Q_OBJECT
public:
    explicit MicMuteButton(QWidget* parent = nullptr);
    void SetMutedState(bool muted);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    bool muted_ = false;
};

// OOPZ-inspired dark card for one room member (including self)
class MemberCardWidget : public QFrame {
    Q_OBJECT
public:
    explicit MemberCardWidget(const std::string& memberId, AvatarLoader* avatarLoader, QWidget* parent = nullptr);

    const std::string& MemberId() const { return memberId_; }
    void UpdateState(const MemberInfo& info, int trackNumber);
    void RefreshAvatarIfMatches(const QString& source);

signals:
    void MuteToggled(const QString& memberId, bool nextMuted);

private:
    void ApplyCardStyle(bool talking);

    std::string memberId_;
    AvatarLoader* avatarLoader_ = nullptr;
    QString currentAvatarSource_;
    bool currentTalking_ = false;
    bool currentMuted_ = false;
    bool currentUserMuted_ = false;
    bool currentIsSelf_ = false;
    int currentTrackNum_ = -1;
    int currentVisualState_ = -1; // 0=idle, 1=talking, 2=muted, 3=userMuted
    QString currentName_;

    CircularAvatarWidget* avatarWidget_ = nullptr;
    QLabel* nameLabel_ = nullptr;
    QLabel* selfBadge_ = nullptr;
    QLabel* trackBadge_ = nullptr;
    QLabel* stateLabel_ = nullptr;
    MiniLevelBar* levelBar_ = nullptr;
    MicMuteButton* muteBtn_ = nullptr;
};

} // namespace oopz
