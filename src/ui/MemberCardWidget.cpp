#include "ui/MemberCardWidget.h"

#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace oopz {

// ---------------------------------------------------------------------------
// CircularAvatarWidget
// ---------------------------------------------------------------------------
CircularAvatarWidget::CircularAvatarWidget(QWidget* parent) : QWidget(parent) {
    setFixedSize(44, 44);
}

void CircularAvatarWidget::SetData(const QPixmap& pixmap, const QString& fallbackInitial,
                                   bool talking, bool muted) {
    const qint64 nextKey = pixmap.isNull() ? 0 : pixmap.cacheKey();
    if (nextKey == pixmapKey_ && fallbackInitial == initial_ &&
        talking == talking_ && muted == muted_) {
        return;
    }
    pixmap_ = pixmap;
    pixmapKey_ = nextKey;
    initial_ = fallbackInitial;
    talking_ = talking;
    muted_ = muted;
    update();
}

void CircularAvatarWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QRectF outer(1.5, 1.5, width() - 3.0, height() - 3.0);
    const QRectF inner = outer.adjusted(3.0, 3.0, -3.0, -3.0);

    // Outer speaking ring (OOPZ emerald green)
    if (talking_ && !muted_) {
        QPen ringPen(QColor(0x22, 0xC5, 0x5E), 2.2);
        p.setPen(ringPen);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(outer);
    } else {
        QPen ringPen(QColor(0x2C, 0x2F, 0x36), 1.0);
        p.setPen(ringPen);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(outer);
    }

    // Clipped circular avatar
    p.save();
    QPainterPath clip;
    clip.addEllipse(inner);
    p.setClipPath(clip);

    if (!pixmap_.isNull()) {
        // Center-crop square from pixmap
        const int side = std::min(pixmap_.width(), pixmap_.height());
        const QRect src((pixmap_.width() - side) / 2, (pixmap_.height() - side) / 2, side, side);
        p.drawPixmap(inner.toRect(), pixmap_, src);
    } else {
        QLinearGradient grad(inner.topLeft(), inner.bottomRight());
        grad.setColorAt(0.0, QColor(0x2B, 0x2E, 0x38));
        grad.setColorAt(1.0, QColor(0x1E, 0x20, 0x28));
        p.fillRect(inner, grad);

        p.setPen(QColor(0xE2, 0xE5, 0xEC));
        QFont f = font();
        f.setPixelSize(15);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.drawText(inner, Qt::AlignCenter, initial_.isEmpty() ? QStringLiteral("?") : initial_);
    }
    p.restore();

    // Small status dot at bottom-right
    if (muted_) {
        const QRectF badge(width() - 14.0, height() - 14.0, 12.0, 12.0);
        p.setPen(QPen(QColor(0x1A, 0x1B, 0x1F), 1.8));
        p.setBrush(QColor(0xEF, 0x44, 0x44));
        p.drawEllipse(badge);
    } else if (talking_) {
        const QRectF badge(width() - 13.0, height() - 13.0, 10.0, 10.0);
        p.setPen(QPen(QColor(0x1A, 0x1B, 0x1F), 1.8));
        p.setBrush(QColor(0x22, 0xC5, 0x5E));
        p.drawEllipse(badge);
    }
}

// ---------------------------------------------------------------------------
// MiniLevelBar
// ---------------------------------------------------------------------------
MiniLevelBar::MiniLevelBar(QWidget* parent) : QWidget(parent) {
    setFixedHeight(4);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void MiniLevelBar::SetLevel(float level01, bool talking, bool muted) {
    const float clamped = std::clamp(level01, 0.0f, 1.0f);
    if (std::fabs(clamped - level_) < 0.008f && talking == talking_ && muted == muted_) return;
    level_ = clamped;
    talking_ = talking;
    muted_ = muted;
    update();
}

void MiniLevelBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF bg(0, 0, width(), height());
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x26, 0x28, 0x30));
    p.drawRoundedRect(bg, 2.0, 2.0);

    if (level_ > 0.005f && !muted_) {
        const qreal w = std::max<qreal>(4.0, width() * static_cast<qreal>(level_));
        const QRectF fill(0, 0, w, height());
        QLinearGradient grad(0, 0, width(), 0);
        grad.setColorAt(0.0, talking_ ? QColor(0x16, 0xA3, 0x4A) : QColor(0x3B, 0x82, 0xF6));
        grad.setColorAt(1.0, talking_ ? QColor(0x4A, 0xDE, 0x80) : QColor(0x60, 0xA5, 0xFA));
        p.setBrush(grad);
        p.drawRoundedRect(fill, 2.0, 2.0);
    }
}

// ---------------------------------------------------------------------------
// MicMuteButton (crisp OOPZ-style vector mic icon)
// ---------------------------------------------------------------------------
MicMuteButton::MicMuteButton(QWidget* parent) : QPushButton(parent) {
    setFixedSize(28, 28);
    setCursor(Qt::PointingHandCursor);
    setFlat(true);
    setToolTip(QStringLiteral("静音 / 取消静音此音轨"));
}

void MicMuteButton::SetMutedState(bool muted) {
    if (muted_ == muted) return;
    muted_ = muted;
    update();
}

void MicMuteButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF bg(0.5, 0.5, width() - 1.0, height() - 1.0);
    if (muted_) {
        p.setPen(QPen(QColor(0xEF, 0x44, 0x44, 120), 1.0));
        p.setBrush(QColor(0xEF, 0x44, 0x44, 38));
    } else if (underMouse()) {
        p.setPen(QPen(QColor(0x3B, 0x3E, 0x48), 1.0));
        p.setBrush(QColor(0x2A, 0x2D, 0x36));
    } else {
        p.setPen(QPen(QColor(0x2B, 0x2E, 0x36), 1.0));
        p.setBrush(QColor(0x20, 0x22, 0x28));
    }
    p.drawRoundedRect(bg, 7.0, 7.0);

    const QColor fg = muted_ ? QColor(0xF8, 0x71, 0x71)
                             : (underMouse() ? QColor(0xF2, 0xF3, 0xF5) : QColor(0x9E, 0xA4, 0xAE));
    QPen iconPen(fg, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(iconPen);
    p.setBrush(Qt::NoBrush);

    // Capsule body
    p.drawRoundedRect(QRectF(11.5, 7.0, 5.0, 8.5), 2.5, 2.5);
    // U-arc cradle
    p.drawArc(QRectF(9.0, 10.0, 10.0, 8.5), 180 * 16, 180 * 16);
    // Stand + base
    p.drawLine(QPointF(14.0, 18.5), QPointF(14.0, 21.0));
    p.drawLine(QPointF(11.5, 21.0), QPointF(16.5, 21.0));

    if (muted_) {
        QPen slashPen(QColor(0xEF, 0x44, 0x44), 1.8, Qt::SolidLine, Qt::RoundCap);
        p.setPen(slashPen);
        p.drawLine(QPointF(8.0, 8.0), QPointF(20.0, 20.0));
    }
}

// ---------------------------------------------------------------------------
// MemberCardWidget
// ---------------------------------------------------------------------------
MemberCardWidget::MemberCardWidget(const std::string& memberId, AvatarLoader* avatarLoader, QWidget* parent)
    : QFrame(parent), memberId_(memberId), avatarLoader_(avatarLoader) {
    setObjectName(QStringLiteral("oopzMemberCard"));
    setFixedHeight(62);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(10, 8, 10, 8);
    root->setSpacing(10);

    avatarWidget_ = new CircularAvatarWidget(this);
    root->addWidget(avatarWidget_, 0, Qt::AlignVCenter);

    auto* center = new QVBoxLayout();
    center->setContentsMargins(0, 1, 0, 1);
    center->setSpacing(5);

    auto* topRow = new QHBoxLayout();
    topRow->setContentsMargins(0, 0, 0, 0);
    topRow->setSpacing(6);

    nameLabel_ = new QLabel(this);
    nameLabel_->setStyleSheet(QStringLiteral(
        "color: #F2F3F5; font-size: 13px; font-weight: 600; background: transparent;"));
    nameLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    topRow->addWidget(nameLabel_, 1);

    selfBadge_ = new QLabel(QStringLiteral("我"), this);
    selfBadge_->setStyleSheet(QStringLiteral(
        "color: #93C5FD; background: #1E293B; border-radius: 4px; "
        "padding: 1px 5px; font-size: 10px; font-weight: 600;"));
    selfBadge_->hide();
    topRow->addWidget(selfBadge_, 0, Qt::AlignVCenter);

    trackBadge_ = new QLabel(this);
    trackBadge_->setStyleSheet(QStringLiteral(
        "color: #949BA4; background: #23252B; border-radius: 4px; "
        "padding: 1px 6px; font-size: 10px;"));
    topRow->addWidget(trackBadge_, 0, Qt::AlignVCenter);

    center->addLayout(topRow);

    auto* bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 0, 0, 0);
    bottomRow->setSpacing(8);

    stateLabel_ = new QLabel(this);
    stateLabel_->setFixedWidth(52);
    stateLabel_->setStyleSheet(QStringLiteral(
        "color: #6E737D; font-size: 11px; background: transparent;"));
    bottomRow->addWidget(stateLabel_, 0, Qt::AlignVCenter);

    levelBar_ = new MiniLevelBar(this);
    bottomRow->addWidget(levelBar_, 1, Qt::AlignVCenter);

    center->addLayout(bottomRow);
    root->addLayout(center, 1);

    muteBtn_ = new MicMuteButton(this);
    connect(muteBtn_, &QPushButton::clicked, this, [this]() {
        emit MuteToggled(QString::fromStdString(memberId_), !currentUserMuted_);
    });
    root->addWidget(muteBtn_, 0, Qt::AlignVCenter);

    ApplyCardStyle(false);
}

void MemberCardWidget::ApplyCardStyle(bool talking) {
    if (talking) {
        setStyleSheet(QStringLiteral(
            "QFrame#oopzMemberCard { background: #18231D; border: 1px solid rgba(34, 197, 94, 150); "
            "border-radius: 10px; }"));
    } else {
        setStyleSheet(QStringLiteral(
            "QFrame#oopzMemberCard { background: #1A1B1F; border: 1px solid #26282E; "
            "border-radius: 10px; }"
            "QFrame#oopzMemberCard:hover { background: #202227; border: 1px solid #30333B; }"));
    }
}

void MemberCardWidget::UpdateState(const MemberInfo& info, int trackNumber) {
    const QString displayName = QString::fromStdString(info.name.empty() ? info.id : info.name);
    if (displayName != currentName_) {
        currentName_ = displayName;
        nameLabel_->setText(displayName);
        nameLabel_->setToolTip(displayName);
    }

    const bool nextIsSelf = (info.id == kTrackIdSelf || info.isSelf);
    if (nextIsSelf != currentIsSelf_) {
        currentIsSelf_ = nextIsSelf;
        selfBadge_->setVisible(nextIsSelf);
    }
    if (trackNumber != currentTrackNum_) {
        currentTrackNum_ = trackNumber;
        trackBadge_->setText(QStringLiteral("音轨 %1").arg(trackNumber));
    }

    const bool effectiveMuted = info.muted || info.userMuted;
    const bool effectiveTalking = info.talking && !effectiveMuted;

    if (effectiveTalking != currentTalking_) {
        currentTalking_ = effectiveTalking;
        ApplyCardStyle(effectiveTalking);
    }

    const int nextVisualState = effectiveMuted ? (info.userMuted ? 3 : 2) : (effectiveTalking ? 1 : 0);
    if (nextVisualState != currentVisualState_) {
        currentVisualState_ = nextVisualState;
        if (nextVisualState == 3) {
            stateLabel_->setText(QStringLiteral("已静音"));
            stateLabel_->setStyleSheet(QStringLiteral("color: #EF4444; font-size: 11px; background: transparent;"));
        } else if (nextVisualState == 2) {
            stateLabel_->setText(QStringLiteral("闭麦"));
            stateLabel_->setStyleSheet(QStringLiteral("color: #EF4444; font-size: 11px; background: transparent;"));
        } else if (nextVisualState == 1) {
            stateLabel_->setText(QStringLiteral("说话中"));
            stateLabel_->setStyleSheet(QStringLiteral("color: #22C55E; font-size: 11px; font-weight: 600; background: transparent;"));
        } else {
            stateLabel_->setText(QStringLiteral("静默"));
            stateLabel_->setStyleSheet(QStringLiteral("color: #6E737D; font-size: 11px; background: transparent;"));
        }
    }

    if (currentUserMuted_ != info.userMuted) {
        currentUserMuted_ = info.userMuted;
        muteBtn_->SetMutedState(info.userMuted);
    }

    // Perceptual audio meter scaling (log-like curve so normal voice fills 30%-85%)
    const float visualLevel = std::clamp(std::sqrt(std::max(0.0f, info.rmsLevel)) * 1.45f, 0.0f, 1.0f);
    levelBar_->SetLevel(visualLevel, effectiveTalking, effectiveMuted);

    // Pick best avatar source: prefer local cached file if present, else HTTPS URL
    QString avatarSrc;
    if (!info.localAvatarPath.empty()) {
        avatarSrc = QString::fromStdString(info.localAvatarPath);
    } else if (!info.avatarUrl.empty()) {
        avatarSrc = QString::fromStdString(info.avatarUrl);
    }
    currentAvatarSource_ = avatarSrc;

    QPixmap pm;
    if (avatarLoader_ && !avatarSrc.isEmpty()) {
        pm = avatarLoader_->GetOrRequest(avatarSrc);
    }
    const QString initial = displayName.isEmpty() ? QStringLiteral("?") : displayName.left(1).toUpper();
    currentMuted_ = effectiveMuted;
    avatarWidget_->SetData(pm, initial, effectiveTalking, effectiveMuted);
}

void MemberCardWidget::RefreshAvatarIfMatches(const QString& source) {
    if (source.isEmpty() || source != currentAvatarSource_ || !avatarLoader_) return;
    QPixmap pm = avatarLoader_->GetOrRequest(source);
    if (!pm.isNull()) {
        const QString initial = currentName_.isEmpty() ? QStringLiteral("?") : currentName_.left(1).toUpper();
        avatarWidget_->SetData(pm, initial, currentTalking_, currentMuted_);
    }
}

} // namespace oopz
