#include "ui/OopzDockWidget.h"

#include <QDir>
#include <QHBoxLayout>
#include <QMetaObject>
#include <QPointer>
#include <QScrollArea>
#include <QStandardPaths>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

namespace oopz {

namespace {

QString FormatDurationMs(uint64_t ms) {
    const uint64_t totalSec = ms / 1000;
    const uint64_t h = totalSec / 3600;
    const uint64_t m = (totalSec % 3600) / 60;
    const uint64_t s = totalSec % 60;
    char buf[32];
    if (h > 0) {
        std::snprintf(buf, sizeof(buf), "%02llu:%02llu:%02llu",
                      static_cast<unsigned long long>(h),
                      static_cast<unsigned long long>(m),
                      static_cast<unsigned long long>(s));
    } else {
        std::snprintf(buf, sizeof(buf), "%02llu:%02llu",
                      static_cast<unsigned long long>(m),
                      static_cast<unsigned long long>(s));
    }
    return QString::fromLatin1(buf);
}

QLabel* MakeFieldLabel(const QString& text, QWidget* parent) {
    auto* lbl = new QLabel(text, parent);
    lbl->setStyleSheet(QStringLiteral("color: #B5BAC1; font-size: 12px; background: transparent;"));
    return lbl;
}

const char* kDockStyleSheet = R"QSS(
QWidget#oopzDockRoot {
    background-color: #111214;
    color: #F2F3F5;
    font-family: "Microsoft YaHei UI", "Segoe UI", sans-serif;
}
QScrollArea {
    background: transparent;
    border: none;
}
QScrollBar:vertical {
    background: transparent;
    width: 6px;
    margin: 2px 0;
}
QScrollBar::handle:vertical {
    background: #2D3038;
    border-radius: 3px;
    min-height: 24px;
}
QScrollBar::handle:vertical:hover {
    background: #3F434E;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0px;
}
QFrame#oopzCard {
    background-color: #1A1B1F;
    border: 1px solid #26282E;
    border-radius: 10px;
}
QComboBox, QSpinBox, QLineEdit {
    background-color: #141518;
    color: #F2F3F5;
    border: 1px solid #2C2F37;
    border-radius: 7px;
    padding: 5px 9px;
    font-size: 12px;
    min-height: 20px;
}
QComboBox:hover, QSpinBox:hover, QLineEdit:hover {
    border-color: #3E424D;
}
QComboBox:focus, QSpinBox:focus, QLineEdit:focus {
    border-color: #22C55E;
}
QComboBox::drop-down {
    border: none;
    width: 22px;
}
QComboBox QAbstractItemView {
    background-color: #1A1B1F;
    color: #F2F3F5;
    border: 1px solid #2F323B;
    selection-background-color: #262932;
    outline: none;
}
QCheckBox {
    color: #DBDEE1;
    font-size: 12px;
    spacing: 8px;
    background: transparent;
}
QCheckBox::indicator {
    width: 15px;
    height: 15px;
    border-radius: 4px;
    border: 1px solid #3A3D47;
    background: #141518;
}
QCheckBox::indicator:checked {
    background: #22C55E;
    border-color: #22C55E;
}
QPushButton#oopzSecondaryBtn {
    background-color: #22242A;
    color: #E3E5E8;
    border: 1px solid #2E313A;
    border-radius: 8px;
    padding: 7px 12px;
    font-size: 12px;
    font-weight: 500;
}
QPushButton#oopzSecondaryBtn:hover {
    background-color: #2A2D35;
    border-color: #3C404C;
}
QPushButton#oopzPillBtn {
    background-color: #1C1E23;
    color: #B5BAC1;
    border: 1px solid #2A2D35;
    border-radius: 7px;
    padding: 3px 9px;
    font-size: 11px;
}
QPushButton#oopzPillBtn:hover {
    background-color: #252830;
    color: #F2F3F5;
}
QPushButton#oopzAdvToggle {
    background-color: #17181C;
    color: #949BA4;
    border: 1px solid #24262C;
    border-radius: 8px;
    padding: 7px 12px;
    font-size: 12px;
    text-align: left;
}
QPushButton#oopzAdvToggle:hover {
    background-color: #1E2026;
    color: #E3E5E8;
}
)QSS";

} // namespace

OopzDockWidget::OopzDockWidget(MemberAudioHub* hub, ConfigManager* config,
                               ObsAutoTrackSync* autoSync, SettingsHostActions actions,
                               QWidget* parent)
    : QWidget(parent),
      hub_(hub),
      config_(config),
      autoSync_(autoSync),
      actions_(std::move(actions)) {
    setObjectName(QStringLiteral("oopzDockRoot"));
    setMinimumWidth(320);
    setMinimumHeight(340);
    resize(340, 440);
    setStyleSheet(QString::fromLatin1(kDockStyleSheet));

    avatarLoader_ = new AvatarLoader(this);
    connect(avatarLoader_, &AvatarLoader::AvatarReady, this, [this](const QString& src) {
        for (auto& [id, card] : cardWidgets_) {
            if (card) card->RefreshAvatarIfMatches(src);
        }
    });

    BuildUi();
    LoadSettingsToControls();
    SwitchTab(0);

    uiTimer_ = new QTimer(this);
    uiTimer_->setInterval(50);
    connect(uiTimer_, &QTimer::timeout, this, &OopzDockWidget::OnUiTick);
    uiTimer_->start();

    syncTimer_ = new QTimer(this);
    syncTimer_->setInterval(500);
    connect(syncTimer_, &QTimer::timeout, this, &OopzDockWidget::OnSyncTick);
    syncTimer_->start();
}

OopzDockWidget::~OopzDockWidget() {
    Shutdown();
}

void OopzDockWidget::SetObsReady(bool ready) {
    obsReady_ = ready;
    if (ready) {
        OnSyncTick();
    }
}

void OopzDockWidget::Shutdown() {
    if (uiTimer_) uiTimer_->stop();
    if (syncTimer_) syncTimer_->stop();
    obsReady_ = false;
}

void OopzDockWidget::BuildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(10);

    // Top bar: segmented [状态 | 设置] pill + live status dot
    auto* header = new QHBoxLayout();
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(8);

    auto* segBox = new QFrame(this);
    segBox->setStyleSheet(QStringLiteral(
        "background: #17181C; border: 1px solid #25272E; border-radius: 9px;"));
    auto* segLayout = new QHBoxLayout(segBox);
    segLayout->setContentsMargins(3, 3, 3, 3);
    segLayout->setSpacing(2);

    tabStatusBtn_ = new QPushButton(QStringLiteral("状态"), segBox);
    tabSettingsBtn_ = new QPushButton(QStringLiteral("设置"), segBox);
    tabStatusBtn_->setCursor(Qt::PointingHandCursor);
    tabSettingsBtn_->setCursor(Qt::PointingHandCursor);
    tabStatusBtn_->setFixedHeight(26);
    tabSettingsBtn_->setFixedHeight(26);
    tabStatusBtn_->setMinimumWidth(56);
    tabSettingsBtn_->setMinimumWidth(56);
    connect(tabStatusBtn_, &QPushButton::clicked, this, [this]() { SwitchTab(0); });
    connect(tabSettingsBtn_, &QPushButton::clicked, this, [this]() { SwitchTab(1); });

    segLayout->addWidget(tabStatusBtn_);
    segLayout->addWidget(tabSettingsBtn_);
    header->addWidget(segBox, 0, Qt::AlignLeft);

    header->addStretch(1);

    auto* statusPill = new QFrame(this);
    statusPill->setStyleSheet(QStringLiteral(
        "background: #17181C; border: 1px solid #25272E; border-radius: 11px;"));
    auto* pillLay = new QHBoxLayout(statusPill);
    pillLay->setContentsMargins(9, 4, 10, 4);
    pillLay->setSpacing(6);

    statusDot_ = new QLabel(statusPill);
    statusDot_->setFixedSize(7, 7);
    statusDot_->setStyleSheet(QStringLiteral("background: #64748B; border-radius: 3px;"));
    pillLay->addWidget(statusDot_);

    statusBadgeText_ = new QLabel(QStringLiteral("待机"), statusPill);
    statusBadgeText_->setStyleSheet(QStringLiteral(
        "color: #C4C9D2; font-size: 11px; font-weight: 500; background: transparent;"));
    pillLay->addWidget(statusBadgeText_);

    header->addWidget(statusPill, 0, Qt::AlignRight);
    root->addLayout(header);

    // Main stacked pages: 0 = 状态, 1 = 设置
    pages_ = new QStackedWidget(this);
    pages_->addWidget(BuildStatusPage());
    pages_->addWidget(BuildSettingsPage());
    root->addWidget(pages_, 1);
}

QWidget* OopzDockWidget::BuildStatusPage() {
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(8);

    // Compact channel info + quick utility pills
    auto* subBar = new QHBoxLayout();
    subBar->setContentsMargins(2, 0, 2, 0);
    subBar->setSpacing(6);

    channelTitleLabel_ = new QLabel(QStringLiteral("语音频道"), page);
    channelTitleLabel_->setStyleSheet(QStringLiteral(
        "color: #8E9297; font-size: 12px; font-weight: 500; background: transparent;"));
    subBar->addWidget(channelTitleLabel_, 1);

    quickWebBtn_ = new QPushButton(QStringLiteral("网页版"), page);
    quickWebBtn_->setObjectName(QStringLiteral("oopzPillBtn"));
    quickWebBtn_->setCursor(Qt::PointingHandCursor);
    quickWebBtn_->setToolTip(QStringLiteral("打开内置 OOPZ 网页版窗口"));
    connect(quickWebBtn_, &QPushButton::clicked, this, [this]() {
        if (actions_.onLaunchWebApp) actions_.onLaunchWebApp();
    });
    subBar->addWidget(quickWebBtn_);

    quickFolderBtn_ = new QPushButton(QStringLiteral("录轨目录"), page);
    quickFolderBtn_->setObjectName(QStringLiteral("oopzPillBtn"));
    quickFolderBtn_->setCursor(Qt::PointingHandCursor);
    connect(quickFolderBtn_, &QPushButton::clicked, this, [this]() {
        if (!actions_.onOpenFolder) return;
        std::string dir;
        if (hub_) dir = hub_->GetSystemStatus().recording.sessionDir;
        if (dir.empty() && config_) {
            const auto c = config_->Get();
            if (!c.followObsOutputDir && !c.customOutputDir.empty()) dir = c.customOutputDir;
        }
        if (dir.empty()) {
            const char* up = std::getenv("USERPROFILE");
            auto p = (up ? Utf8ToPath(up) / "Videos" : std::filesystem::temp_directory_path()) / "OBS-OOPZ-Tracks";
            std::error_code ec;
            std::filesystem::create_directories(p, ec);
            dir = PathToUtf8(p);
        }
        actions_.onOpenFolder(dir);
    });
    subBar->addWidget(quickFolderBtn_);
    lay->addLayout(subBar);

    // Scrollable member cards
    auto* scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    memberListContainer_ = new QWidget(scroll);
    memberListContainer_->setStyleSheet(QStringLiteral("background: transparent;"));
    memberListLayout_ = new QVBoxLayout(memberListContainer_);
    memberListLayout_->setContentsMargins(0, 0, 2, 0);
    memberListLayout_->setSpacing(7);
    memberListLayout_->addStretch(1);

    scroll->setWidget(memberListContainer_);
    lay->addWidget(scroll, 1);

    // Conditional minimal 1-line hint (hidden by default)
    hintBanner_ = new QLabel(page);
    hintBanner_->setWordWrap(true);
    hintBanner_->setStyleSheet(QStringLiteral(
        "background: #181A1F; color: #949BA4; border: 1px solid #262932; "
        "border-radius: 8px; padding: 7px 10px; font-size: 11px;"));
    hintBanner_->hide();
    lay->addWidget(hintBanner_);

    return page;
}

QWidget* OopzDockWidget::BuildSettingsPage() {
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* container = new QWidget(scroll);
    container->setStyleSheet(QStringLiteral("background: transparent;"));
    auto* lay = new QVBoxLayout(container);
    lay->setContentsMargins(0, 0, 2, 4);
    lay->setSpacing(10);

    // 1. Essential settings card
    auto* basicCard = new QFrame(container);
    basicCard->setObjectName(QStringLiteral("oopzCard"));
    auto* bLay = new QVBoxLayout(basicCard);
    bLay->setContentsMargins(12, 12, 12, 12);
    bLay->setSpacing(10);

    bLay->addWidget(MakeFieldLabel(QStringLiteral("工作模式"), basicCard));
    modeCombo_ = new QComboBox(basicCard);
    modeCombo_->addItem(QStringLiteral("网页版（默认推荐：多人独立分轨）"), static_cast<int>(CaptureMode::WebOnly));
    modeCombo_->addItem(QStringLiteral("桌面端主号 + 录轨小号（独立分轨）"), static_cast<int>(CaptureMode::CompanionWebDesktop));
    modeCombo_->addItem(QStringLiteral("自动切换（网页版优先 / 桌面端）"), static_cast<int>(CaptureMode::AutoWebFirst));
    modeCombo_->addItem(QStringLiteral("仅桌面端（仅单人轮流说话分轨）"), static_cast<int>(CaptureMode::DesktopOnly));
    bLay->addWidget(modeCombo_);

    bLay->addWidget(MakeFieldLabel(QStringLiteral("分轨录音格式"), basicCard));
    formatCombo_ = new QComboBox(basicCard);
    formatCombo_->addItem(QStringLiteral("WAV 16-bit（通用推荐）"), static_cast<int>(AudioFileFormat::Wav16));
    formatCombo_->addItem(QStringLiteral("WAV 24-bit"), static_cast<int>(AudioFileFormat::Wav24));
    formatCombo_->addItem(QStringLiteral("WAV 32-bit 浮点"), static_cast<int>(AudioFileFormat::WavFloat32));
    formatCombo_->addItem(QStringLiteral("FLAC 16-bit 无损压缩"), static_cast<int>(AudioFileFormat::Flac16));
    formatCombo_->addItem(QStringLiteral("FLAC 24-bit 无损压缩"), static_cast<int>(AudioFileFormat::Flac24));
    bLay->addWidget(formatCombo_);

    autoLaunchWebCheck_ = new QCheckBox(QStringLiteral("打开 OBS 时自动打开 OOPZ 网页版 / 小号窗口"), basicCard);
    bLay->addWidget(autoLaunchWebCheck_);

    syncRecCheck_ = new QCheckBox(QStringLiteral("随 OBS 录制自动生成每人独立音轨与字幕"), basicCard);
    bLay->addWidget(syncRecCheck_);

    openWebSettingsBtn_ = new QPushButton(QStringLiteral("打开 OOPZ 网页版窗口"), basicCard);
    openWebSettingsBtn_->setObjectName(QStringLiteral("oopzSecondaryBtn"));
    openWebSettingsBtn_->setCursor(Qt::PointingHandCursor);
    connect(openWebSettingsBtn_, &QPushButton::clicked, this, [this]() {
        if (actions_.onLaunchWebApp) actions_.onLaunchWebApp();
    });
    bLay->addWidget(openWebSettingsBtn_);

    lay->addWidget(basicCard);

    // 2. Collapsible Advanced Settings (collapsed by default)
    advToggleBtn_ = new QPushButton(QStringLiteral("▸  高级设置"), container);
    advToggleBtn_->setObjectName(QStringLiteral("oopzAdvToggle"));
    advToggleBtn_->setCursor(Qt::PointingHandCursor);
    lay->addWidget(advToggleBtn_);

    advPanel_ = new QFrame(container);
    advPanel_->setObjectName(QStringLiteral("oopzCard"));
    advPanel_->hide();
    auto* aLay = new QVBoxLayout(advPanel_);
    aLay->setContentsMargins(12, 12, 12, 12);
    aLay->setSpacing(9);

    companionMinCheck_ = new QCheckBox(QStringLiteral("录轨小号窗口后台最小化启动"), advPanel_);
    webMutePageCheck_ = new QCheckBox(QStringLiteral("网页版模式下静音原网页声音（仅用 OBS 监听时勾）"), advPanel_);
    assignTrack1Check_ = new QCheckBox(QStringLiteral("新建音轨时同时勾选 1 号音轨（默认不勾）"), advPanel_);
    autoEnableOverlayCheck_ = new QCheckBox(QStringLiteral("自动开启 OOPZ 桌面端本地联动"), advPanel_);
    autoHideOverlayCheck_ = new QCheckBox(QStringLiteral("自动隐藏 OOPZ 自带游戏悬浮窗"), advPanel_);
    aLay->addWidget(companionMinCheck_);
    aLay->addWidget(webMutePageCheck_);
    aLay->addWidget(assignTrack1Check_);
    aLay->addWidget(autoEnableOverlayCheck_);
    aLay->addWidget(autoHideOverlayCheck_);

    aLay->addWidget(MakeFieldLabel(QStringLiteral("桌面端进程名"), advPanel_));
    processCombo_ = new QComboBox(advPanel_);
    processCombo_->setEditable(true);
    aLay->addWidget(processCombo_);

    auto* portRow = new QHBoxLayout();
    portRow->addWidget(MakeFieldLabel(QStringLiteral("桌面端状态端口"), advPanel_), 1);
    portSpin_ = new QSpinBox(advPanel_);
    portSpin_->setRange(1, 65535);
    portSpin_->setFixedWidth(96);
    portRow->addWidget(portSpin_);
    aLay->addLayout(portRow);

    aLay->addWidget(MakeFieldLabel(QStringLiteral("自己的昵称（留空自动识别）"), advPanel_));
    selfNameEdit_ = new QLineEdit(advPanel_);
    selfNameEdit_->setPlaceholderText(QStringLiteral("自动识别 OOPZ 登录账号"));
    aLay->addWidget(selfNameEdit_);

    aLay->addWidget(MakeFieldLabel(QStringLiteral("桌面端多人同时说话策略"), advPanel_));
    overlapCombo_ = new QComboBox(advPanel_);
    overlapCombo_->addItem(QStringLiteral("同时写入发言双方（推荐，不漏音）"), static_cast<int>(OverlapPolicy::DuplicateToSpeakers));
    overlapCombo_->addItem(QStringLiteral("独立叠麦轨（自动新建叠麦音轨）"), static_cast<int>(OverlapPolicy::DedicatedOverlapTrack));
    overlapCombo_->addItem(QStringLiteral("保留先开口主发言人"), static_cast<int>(OverlapPolicy::PrimarySpeakerOnly));
    aLay->addWidget(overlapCombo_);

    auto* timingRow = new QHBoxLayout();
    timingRow->setSpacing(8);
    auto* tailCol = new QVBoxLayout();
    tailCol->setSpacing(4);
    tailCol->addWidget(MakeFieldLabel(QStringLiteral("尾音保持 (ms)"), advPanel_));
    tailHoldSpin_ = new QSpinBox(advPanel_);
    tailHoldSpin_->setRange(0, 2000);
    tailHoldSpin_->setSingleStep(50);
    tailCol->addWidget(tailHoldSpin_);
    timingRow->addLayout(tailCol);

    auto* lookCol = new QVBoxLayout();
    lookCol->setSpacing(4);
    lookCol->addWidget(MakeFieldLabel(QStringLiteral("前瞻缓冲 (ms)"), advPanel_));
    lookaheadSpin_ = new QSpinBox(advPanel_);
    lookaheadSpin_->setRange(0, 200);
    lookaheadSpin_->setSingleStep(10);
    lookCol->addWidget(lookaheadSpin_);
    timingRow->addLayout(lookCol);
    aLay->addLayout(timingRow);

    aLay->addWidget(MakeFieldLabel(QStringLiteral("分轨声道"), advPanel_));
    channelsCombo_ = new QComboBox(advPanel_);
    channelsCombo_->addItem(QStringLiteral("单声道（推荐，省空间）"), 1);
    channelsCombo_->addItem(QStringLiteral("立体声"), 2);
    aLay->addWidget(channelsCombo_);

    followDirCheck_ = new QCheckBox(QStringLiteral("分轨文件跟随 OBS 录像目录"), advPanel_);
    aLay->addWidget(followDirCheck_);

    customDirEdit_ = new QLineEdit(advPanel_);
    customDirEdit_->setPlaceholderText(QStringLiteral("自定义分轨保存目录（取消上方勾选时生效）"));
    aLay->addWidget(customDirEdit_);

    exportSrtCheck_ = new QCheckBox(QStringLiteral("导出 SRT 说话人字幕"), advPanel_);
    exportAudacityCheck_ = new QCheckBox(QStringLiteral("导出 Audacity 标签"), advPanel_);
    exportJsonCheck_ = new QCheckBox(QStringLiteral("导出 JSON 时间线"), advPanel_);
    writeChaptersCheck_ = new QCheckBox(QStringLiteral("写入 OBS 章节标记"), advPanel_);
    aLay->addWidget(exportSrtCheck_);
    aLay->addWidget(exportAudacityCheck_);
    aLay->addWidget(exportJsonCheck_);
    aLay->addWidget(writeChaptersCheck_);

    // Optional Cloud Account / Token section (inside Advanced)
    auto* sep = new QFrame(advPanel_);
    sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet(QStringLiteral("background: #282A32; max-height: 1px; border: none; margin: 4px 0;"));
    aLay->addWidget(sep);

    cloudEnableCheck_ = new QCheckBox(QStringLiteral("启用 OOPZ 账号 / Token 云端同步（可选）"), advPanel_);
    aLay->addWidget(cloudEnableCheck_);

    cloudAuthModeCombo_ = new QComboBox(advPanel_);
    cloudAuthModeCombo_->addItem(QStringLiteral("账号密码登录（手机号 + 密码）"), 0);
    cloudAuthModeCombo_->addItem(QStringLiteral("直接填入 Token / UID"), 1);
    aLay->addWidget(cloudAuthModeCombo_);

    // Password login sub-box
    cloudPasswordBox_ = new QWidget(advPanel_);
    auto* pwLay = new QVBoxLayout(cloudPasswordBox_);
    pwLay->setContentsMargins(0, 0, 0, 0);
    pwLay->setSpacing(6);
    cloudPhoneEdit_ = new QLineEdit(cloudPasswordBox_);
    cloudPhoneEdit_->setPlaceholderText(QStringLiteral("OOPZ 登录手机号"));
    pwLay->addWidget(cloudPhoneEdit_);
    cloudPasswordEdit_ = new QLineEdit(cloudPasswordBox_);
    cloudPasswordEdit_->setEchoMode(QLineEdit::Password);
    cloudPasswordEdit_->setPlaceholderText(QStringLiteral("登录密码（本机 DPAPI 加密保存）"));
    pwLay->addWidget(cloudPasswordEdit_);
    cloudLoginBtn_ = new QPushButton(QStringLiteral("账号登录并连接"), cloudPasswordBox_);
    cloudLoginBtn_->setObjectName(QStringLiteral("oopzSecondaryBtn"));
    cloudLoginBtn_->setCursor(Qt::PointingHandCursor);
    pwLay->addWidget(cloudLoginBtn_);
    aLay->addWidget(cloudPasswordBox_);

    // Direct Token sub-box
    cloudTokenBox_ = new QWidget(advPanel_);
    cloudTokenBox_->hide();
    auto* tkLay = new QVBoxLayout(cloudTokenBox_);
    tkLay->setContentsMargins(0, 0, 0, 0);
    tkLay->setSpacing(6);
    cloudTokenEdit_ = new QLineEdit(cloudTokenBox_);
    cloudTokenEdit_->setEchoMode(QLineEdit::Password);
    cloudTokenEdit_->setPlaceholderText(QStringLiteral("JWT Token (Oopz-Signature)"));
    tkLay->addWidget(cloudTokenEdit_);
    cloudUidEdit_ = new QLineEdit(cloudTokenBox_);
    cloudUidEdit_->setPlaceholderText(QStringLiteral("用户 UID (Oopz-Person)"));
    tkLay->addWidget(cloudUidEdit_);
    cloudDeviceIdEdit_ = new QLineEdit(cloudTokenBox_);
    cloudDeviceIdEdit_->setPlaceholderText(QStringLiteral("Device ID（留空自动生成）"));
    tkLay->addWidget(cloudDeviceIdEdit_);
    cloudBaseUrlEdit_ = new QLineEdit(cloudTokenBox_);
    cloudBaseUrlEdit_->setPlaceholderText(QStringLiteral("网关地址，默认 https://gateway.oopz.cn"));
    tkLay->addWidget(cloudBaseUrlEdit_);
    cloudPrivateKeyEdit_ = new QLineEdit(cloudTokenBox_);
    cloudPrivateKeyEdit_->setEchoMode(QLineEdit::Password);
    cloudPrivateKeyEdit_->setPlaceholderText(QStringLiteral("自定义签名私钥 PEM（一般留空即可）"));
    tkLay->addWidget(cloudPrivateKeyEdit_);
    cloudTokenConnectBtn_ = new QPushButton(QStringLiteral("验证并连接 Token"), cloudTokenBox_);
    cloudTokenConnectBtn_->setObjectName(QStringLiteral("oopzSecondaryBtn"));
    cloudTokenConnectBtn_->setCursor(Qt::PointingHandCursor);
    tkLay->addWidget(cloudTokenConnectBtn_);
    aLay->addWidget(cloudTokenBox_);

    auto* cloudActionRow = new QHBoxLayout();
    cloudActionRow->setSpacing(8);
    cloudStatusLabel_ = new QLabel(QStringLiteral("云端状态：未启用"), advPanel_);
    cloudStatusLabel_->setWordWrap(true);
    cloudStatusLabel_->setStyleSheet(QStringLiteral("color: #8E9297; font-size: 11px; background: transparent;"));
    cloudActionRow->addWidget(cloudStatusLabel_, 1);
    cloudClearBtn_ = new QPushButton(QStringLiteral("清除凭据"), advPanel_);
    cloudClearBtn_->setObjectName(QStringLiteral("oopzPillBtn"));
    cloudClearBtn_->setCursor(Qt::PointingHandCursor);
    cloudActionRow->addWidget(cloudClearBtn_);
    aLay->addLayout(cloudActionRow);

    connect(cloudAuthModeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        cloudPasswordBox_->setVisible(idx == 0);
        cloudTokenBox_->setVisible(idx == 1);
    });

    connect(cloudLoginBtn_, &QPushButton::clicked, this, [this]() {
        if (!actions_.onCloudPasswordLogin) return;
        const std::string phone = cloudPhoneEdit_->text().trimmed().toStdString();
        const std::string pwd = cloudPasswordEdit_->text().toStdString();
        cloudLoginBtn_->setEnabled(false);
        cloudLoginBtn_->setText(QStringLiteral("正在登录..."));
        QPointer<OopzDockWidget> selfPtr(this);
        auto fn = actions_.onCloudPasswordLogin;
        std::thread([selfPtr, fn, phone, pwd]() {
            const auto res = fn(phone, pwd);
            QMetaObject::invokeMethod(selfPtr, [selfPtr, res]() {
                if (!selfPtr) return;
                selfPtr->cloudLoginBtn_->setEnabled(true);
                selfPtr->cloudLoginBtn_->setText(QStringLiteral("账号登录并连接"));
                if (res.ok) {
                    selfPtr->LoadSettingsToControls();
                }
            }, Qt::QueuedConnection);
        }).detach();
    });

    connect(cloudTokenConnectBtn_, &QPushButton::clicked, this, [this]() {
        if (!actions_.onCloudTokenConnect) return;
        const std::string tok = cloudTokenEdit_->text().trimmed().toStdString();
        const std::string uid = cloudUidEdit_->text().trimmed().toStdString();
        const std::string dev = cloudDeviceIdEdit_->text().trimmed().toStdString();
        const std::string pem = cloudPrivateKeyEdit_->text().trimmed().toStdString();
        const std::string url = cloudBaseUrlEdit_->text().trimmed().toStdString();
        cloudTokenConnectBtn_->setEnabled(false);
        cloudTokenConnectBtn_->setText(QStringLiteral("正在验证..."));
        QPointer<OopzDockWidget> selfPtr(this);
        auto fn = actions_.onCloudTokenConnect;
        std::thread([selfPtr, fn, tok, uid, dev, pem, url]() {
            const auto res = fn(tok, uid, dev, pem, url);
            QMetaObject::invokeMethod(selfPtr, [selfPtr, res]() {
                if (!selfPtr) return;
                selfPtr->cloudTokenConnectBtn_->setEnabled(true);
                selfPtr->cloudTokenConnectBtn_->setText(QStringLiteral("验证并连接 Token"));
                if (res.ok) {
                    selfPtr->LoadSettingsToControls();
                }
            }, Qt::QueuedConnection);
        }).detach();
    });

    connect(cloudClearBtn_, &QPushButton::clicked, this, [this]() {
        if (actions_.onCloudClearCredentials) actions_.onCloudClearCredentials();
        LoadSettingsToControls();
    });

    auto* sep2 = new QFrame(advPanel_);
    sep2->setFrameShape(QFrame::HLine);
    sep2->setStyleSheet(QStringLiteral("background: #282A32; max-height: 1px; border: none; margin: 4px 0;"));
    aLay->addWidget(sep2);

    auto* toolsRow = new QHBoxLayout();
    toolsRow->setSpacing(8);
    manualRecBtn_ = new QPushButton(QStringLiteral("手动开始录轨"), advPanel_);
    manualRecBtn_->setObjectName(QStringLiteral("oopzSecondaryBtn"));
    manualRecBtn_->setCursor(Qt::PointingHandCursor);
    connect(manualRecBtn_, &QPushButton::clicked, this, [this]() {
        if (!hub_ || !actions_.onToggleManualRecording) return;
        const bool active = hub_->GetSystemStatus().recording.active;
        actions_.onToggleManualRecording(!active);
    });
    toolsRow->addWidget(manualRecBtn_, 1);

    mockToggleBtn_ = new QPushButton(QStringLiteral("模拟 4 人测试"), advPanel_);
    mockToggleBtn_->setObjectName(QStringLiteral("oopzSecondaryBtn"));
    mockToggleBtn_->setCursor(Qt::PointingHandCursor);
    connect(mockToggleBtn_, &QPushButton::clicked, this, [this]() {
        if (!hub_ || !actions_.onToggleMock) return;
        const bool active = hub_->GetSystemStatus().mockActive;
        actions_.onToggleMock(!active);
    });
    toolsRow->addWidget(mockToggleBtn_, 1);
    aLay->addLayout(toolsRow);

    lay->addWidget(advPanel_);
    lay->addStretch(1);

    connect(advToggleBtn_, &QPushButton::clicked, this, [this]() {
        const bool nextVis = !advPanel_->isVisible();
        advPanel_->setVisible(nextVis);
        advToggleBtn_->setText(nextVis ? QStringLiteral("▾  高级设置") : QStringLiteral("▸  高级设置"));
        if (nextVis) RefreshProcessList();
    });

    // Auto-save whenever any setting changes
    auto bindSave = [this]() { SaveSettingsFromControls(); };
    connect(modeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, bindSave);
    connect(formatCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, bindSave);
    connect(autoLaunchWebCheck_, &QCheckBox::toggled, this, bindSave);
    connect(syncRecCheck_, &QCheckBox::toggled, this, bindSave);
    connect(companionMinCheck_, &QCheckBox::toggled, this, bindSave);
    connect(webMutePageCheck_, &QCheckBox::toggled, this, bindSave);
    connect(assignTrack1Check_, &QCheckBox::toggled, this, bindSave);
    connect(autoEnableOverlayCheck_, &QCheckBox::toggled, this, bindSave);
    connect(autoHideOverlayCheck_, &QCheckBox::toggled, this, bindSave);
    connect(cloudEnableCheck_, &QCheckBox::toggled, this, bindSave);
    connect(processCombo_, &QComboBox::currentTextChanged, this, bindSave);
    connect(portSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, bindSave);
    connect(selfNameEdit_, &QLineEdit::editingFinished, this, bindSave);
    connect(overlapCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, bindSave);
    connect(tailHoldSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, bindSave);
    connect(lookaheadSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, bindSave);
    connect(channelsCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, bindSave);
    connect(followDirCheck_, &QCheckBox::toggled, this, bindSave);
    connect(customDirEdit_, &QLineEdit::editingFinished, this, bindSave);
    connect(exportSrtCheck_, &QCheckBox::toggled, this, bindSave);
    connect(exportAudacityCheck_, &QCheckBox::toggled, this, bindSave);
    connect(exportJsonCheck_, &QCheckBox::toggled, this, bindSave);
    connect(writeChaptersCheck_, &QCheckBox::toggled, this, bindSave);

    scroll->setWidget(container);
    return scroll;
}

void OopzDockWidget::SwitchTab(int index) {
    pages_->setCurrentIndex(index);
    const QString activeCss = QStringLiteral(
        "background: #272932; color: #F2F3F5; border: none; border-radius: 6px; "
        "font-size: 12px; font-weight: 600; padding: 0 12px;");
    const QString idleCss = QStringLiteral(
        "background: transparent; color: #8E9297; border: none; border-radius: 6px; "
        "font-size: 12px; font-weight: 500; padding: 0 12px;");
    tabStatusBtn_->setStyleSheet(index == 0 ? activeCss : idleCss);
    tabSettingsBtn_->setStyleSheet(index == 1 ? activeCss : idleCss);
}

void OopzDockWidget::RefreshProcessList() {
    if (!processCombo_ || !config_) return;
    loadingSettings_ = true;
    const QString current = QString::fromStdString(config_->Get().desktopProcessName);
    processCombo_->clear();
    processCombo_->addItem(QStringLiteral("oopz.exe"));
    if (actions_.onListProcesses) {
        auto procs = actions_.onListProcesses();
        for (const auto& p : procs) {
            const QString nm = QString::fromStdString(p.name);
            if (nm.compare(QStringLiteral("oopz.exe"), Qt::CaseInsensitive) == 0) continue;
            if (processCombo_->findText(nm, Qt::MatchFixedString) < 0) {
                processCombo_->addItem(nm);
            }
        }
    }
    processCombo_->setCurrentText(current.isEmpty() ? QStringLiteral("oopz.exe") : current);
    loadingSettings_ = false;
}

void OopzDockWidget::LoadSettingsToControls() {
    if (!config_) return;
    loadingSettings_ = true;
    const auto cfg = config_->Get();

    auto setComboByData = [](QComboBox* cb, int val) {
        int idx = cb->findData(val);
        if (idx >= 0) cb->setCurrentIndex(idx);
    };

    setComboByData(modeCombo_, static_cast<int>(cfg.captureMode));
    setComboByData(formatCombo_, static_cast<int>(cfg.audioFormat));
    autoLaunchWebCheck_->setChecked(cfg.autoLaunchWebOnStart);
    syncRecCheck_->setChecked(cfg.syncWithObsRecording);

    companionMinCheck_->setChecked(cfg.companionStartMinimized);
    webMutePageCheck_->setChecked(cfg.webMuteOriginalPage);
    assignTrack1Check_->setChecked(cfg.autoAssignTrack1Master);
    autoEnableOverlayCheck_->setChecked(cfg.autoEnableDesktopOverlay);
    autoHideOverlayCheck_->setChecked(cfg.autoHideDesktopOverlay);

    processCombo_->setCurrentText(QString::fromStdString(cfg.desktopProcessName));
    portSpin_->setValue(cfg.desktopWsPort);
    selfNameEdit_->setText(QString::fromStdString(cfg.selfMemberName));
    setComboByData(overlapCombo_, static_cast<int>(cfg.overlapPolicy));
    tailHoldSpin_->setValue(cfg.desktopTailHoldMs);
    lookaheadSpin_->setValue(cfg.desktopLookaheadMs);
    setComboByData(channelsCombo_, cfg.outputChannels);
    followDirCheck_->setChecked(cfg.followObsOutputDir);
    customDirEdit_->setText(QString::fromStdString(cfg.customOutputDir));
    customDirEdit_->setEnabled(!cfg.followObsOutputDir);
    exportSrtCheck_->setChecked(cfg.exportSrt);
    exportAudacityCheck_->setChecked(cfg.exportAudacityLabels);
    exportJsonCheck_->setChecked(cfg.exportJsonTimeline);
    writeChaptersCheck_->setChecked(cfg.writeObsChapters);

    cloudEnableCheck_->setChecked(cfg.cloudApiEnabled);
    cloudPhoneEdit_->setText(QString::fromStdString(cfg.cloudPhone));
    cloudPasswordEdit_->setText(QString::fromStdString(cfg.cloudPassword));
    cloudTokenEdit_->setText(QString::fromStdString(cfg.cloudJwtToken));
    cloudUidEdit_->setText(QString::fromStdString(cfg.cloudPersonUid));
    cloudDeviceIdEdit_->setText(QString::fromStdString(cfg.cloudDeviceId));
    cloudBaseUrlEdit_->setText(QString::fromStdString(cfg.cloudBaseUrl.empty() ? "https://gateway.oopz.cn" : cfg.cloudBaseUrl));
    cloudPrivateKeyEdit_->setText(QString::fromStdString(cfg.cloudPrivateKeyPem));

    loadingSettings_ = false;
}

void OopzDockWidget::SaveSettingsFromControls() {
    if (loadingSettings_ || !config_) return;

    auto cfg = config_->Get();
    const std::string oldProc = cfg.desktopProcessName;
    const uint16_t oldPort = cfg.desktopWsPort;
    const bool oldAutoEn = cfg.autoEnableDesktopOverlay;
    const bool oldAutoHide = cfg.autoHideDesktopOverlay;
    const bool oldCloudEn = cfg.cloudApiEnabled;

    cfg.captureMode = static_cast<CaptureMode>(modeCombo_->currentData().toInt());
    cfg.audioFormat = static_cast<AudioFileFormat>(formatCombo_->currentData().toInt());
    cfg.autoLaunchWebOnStart = autoLaunchWebCheck_->isChecked();
    cfg.syncWithObsRecording = syncRecCheck_->isChecked();

    cfg.companionStartMinimized = companionMinCheck_->isChecked();
    cfg.webMuteOriginalPage = webMutePageCheck_->isChecked();
    cfg.autoAssignTrack1Master = assignTrack1Check_->isChecked();
    cfg.autoEnableDesktopOverlay = autoEnableOverlayCheck_->isChecked();
    cfg.autoHideDesktopOverlay = autoHideOverlayCheck_->isChecked();

    const QString procText = processCombo_->currentText().trimmed();
    if (!procText.isEmpty()) cfg.desktopProcessName = procText.toStdString();
    cfg.desktopWsPort = static_cast<uint16_t>(portSpin_->value());
    cfg.selfMemberName = selfNameEdit_->text().trimmed().toStdString();
    cfg.overlapPolicy = static_cast<OverlapPolicy>(overlapCombo_->currentData().toInt());
    cfg.desktopTailHoldMs = tailHoldSpin_->value();
    cfg.desktopLookaheadMs = lookaheadSpin_->value();
    cfg.outputChannels = channelsCombo_->currentData().toInt();
    cfg.followObsOutputDir = followDirCheck_->isChecked();
    customDirEdit_->setEnabled(!cfg.followObsOutputDir);
    cfg.customOutputDir = customDirEdit_->text().trimmed().toStdString();
    cfg.exportSrt = exportSrtCheck_->isChecked();
    cfg.exportAudacityLabels = exportAudacityCheck_->isChecked();
    cfg.exportJsonTimeline = exportJsonCheck_->isChecked();
    cfg.writeObsChapters = writeChaptersCheck_->isChecked();
    cfg.cloudApiEnabled = cloudEnableCheck_->isChecked();

    config_->Update(cfg, true);

    if ((oldProc != cfg.desktopProcessName || oldPort != cfg.desktopWsPort) &&
        actions_.onRestartDesktopCapture) {
        actions_.onRestartDesktopCapture();
    }
    if ((oldAutoEn != cfg.autoEnableDesktopOverlay || oldAutoHide != cfg.autoHideDesktopOverlay) &&
        actions_.onApplyDesktopOverlayOptions) {
        actions_.onApplyDesktopOverlayOptions();
    }
    if (oldCloudEn != cfg.cloudApiEnabled && actions_.onRestartCloudApi) {
        actions_.onRestartCloudApi();
    }
}

void OopzDockWidget::OnUiTick() {
    if (!hub_) return;
    hub_->DecayLevels();

    const auto status = hub_->GetSystemStatus();
    const auto members = hub_->GetMembers();

    const auto cfg = config_ ? config_->Get() : PluginConfig{};
    const bool isCompanion = (cfg.captureMode == CaptureMode::CompanionWebDesktop);
    const bool isWebPreferred = (cfg.captureMode == CaptureMode::WebOnly || isCompanion);

    if (quickWebBtn_) {
        quickWebBtn_->setText(isCompanion ? QStringLiteral("录轨小号") : QStringLiteral("网页版"));
        quickWebBtn_->setToolTip(isCompanion ? QStringLiteral("打开独立登录的录轨小号窗口（已自动静音防回声）")
                                             : QStringLiteral("打开内置 OOPZ 网页版窗口（多人独立分轨）"));
    }

    // Update top status badge (only mutate style/text when changed to avoid 20Hz repolish)
    QString nextDotColor;
    QString nextBadgeText;
    if (status.recording.active) {
        nextDotColor = QStringLiteral("#F43F5E");
        nextBadgeText = QStringLiteral("录制 %1").arg(FormatDurationMs(status.recording.elapsedMs));
    } else if (status.mockActive) {
        nextDotColor = QStringLiteral("#38BDF8");
        nextBadgeText = QStringLiteral("模拟 · %1 人").arg(members.size());
    } else if (status.webBridgeConnected) {
        nextDotColor = QStringLiteral("#22C55E");
        nextBadgeText = QStringLiteral("%1 · %2 人")
                            .arg(isCompanion ? QStringLiteral("小号分轨") : QStringLiteral("网页版"))
                            .arg(members.size());
    } else if (!isWebPreferred && (status.desktopWsConnected || status.desktopWasapiActive)) {
        nextDotColor = QStringLiteral("#22C55E");
        nextBadgeText = QStringLiteral("桌面端 · %1 人").arg(members.size());
    } else {
        nextDotColor = QStringLiteral("#64748B");
        nextBadgeText = isCompanion ? QStringLiteral("待连小号") : QStringLiteral("等待进房");
    }
    if (nextDotColor != lastStatusDotColor_) {
        lastStatusDotColor_ = nextDotColor;
        statusDot_->setStyleSheet(QStringLiteral("background: %1; border-radius: 3px;").arg(nextDotColor));
    }
    if (nextBadgeText != lastStatusBadgeText_) {
        lastStatusBadgeText_ = nextBadgeText;
        statusBadgeText_->setText(nextBadgeText);
    }

    // Update channel title (concise so it never clips next to quick pills)
    QString nextChannelTitle;
    if (status.mockActive) {
        nextChannelTitle = QStringLiteral("模拟房间 · %1 轨").arg(members.size());
    } else if (status.webBridgeConnected) {
        const QString ch = status.webChannelName.empty()
                               ? (isCompanion ? QStringLiteral("小号伴随") : QStringLiteral("网页版"))
                               : QString::fromStdString(status.webChannelName);
        nextChannelTitle = QStringLiteral("%1 · %2 轨").arg(ch).arg(members.size());
    } else if (!isWebPreferred && (status.desktopWsConnected || status.desktopWasapiActive)) {
        const QString stateTxt = (status.desktopInVoice || status.desktopLocalInVoiceRoom)
                                     ? QStringLiteral("语音中")
                                     : QStringLiteral("桌面端");
        nextChannelTitle = QStringLiteral("%1 · %2 轨").arg(stateTxt).arg(members.size());
    } else {
        nextChannelTitle = isCompanion ? QStringLiteral("桌面端+小号 · %1 轨").arg(members.size())
                                       : QStringLiteral("网页版 · %1 轨").arg(members.size());
    }
    if (nextChannelTitle != lastChannelTitleText_) {
        lastChannelTitleText_ = nextChannelTitle;
        channelTitleLabel_->setText(nextChannelTitle);
    }

    // Contextual 1-line guidance only when not yet connected
    if (!status.mockActive && !status.webBridgeConnected && isCompanion) {
        hintBanner_->setText(QStringLiteral(
            "桌面端正常通话；点击上方「录轨小号」登录小号进入同一频道即可独立分轨"));
        hintBanner_->show();
    } else if (!status.mockActive && !status.webBridgeConnected && cfg.captureMode == CaptureMode::WebOnly) {
        hintBanner_->setText(QStringLiteral(
            "点击上方「网页版」登录并进入 OOPZ 语音频道，多人同时说话独立分轨"));
        hintBanner_->show();
    } else if (!status.mockActive && !status.webBridgeConnected && !status.cloudApiInVoice &&
               status.desktopOverlayAutoEnabledPendingRestart && status.desktopWsMessages == 0) {
        hintBanner_->setText(QStringLiteral(
            "已自动开启 OOPZ 桌面端联动，重启 OOPZ 后生效（或点上方「网页版」）"));
        hintBanner_->show();
    } else {
        hintBanner_->hide();
    }

    if (cloudStatusLabel_) {
        if (!status.cloudApiLastError.empty()) {
            cloudStatusLabel_->setText(QStringLiteral("云端错误：%1").arg(QString::fromStdString(status.cloudApiLastError)));
            cloudStatusLabel_->setStyleSheet(QStringLiteral("color: #F87171; font-size: 11px; background: transparent;"));
        } else if (status.cloudApiConnected) {
            cloudStatusLabel_->setText(QString::fromStdString(status.cloudApiStatusText.empty() ? "云端已连接" : status.cloudApiStatusText));
            cloudStatusLabel_->setStyleSheet(QStringLiteral("color: #22C55E; font-size: 11px; background: transparent;"));
        } else {
            cloudStatusLabel_->setText(QStringLiteral("云端状态：%1").arg(
                QString::fromStdString(status.cloudApiStatusText.empty() ? "未启用" : status.cloudApiStatusText)));
            cloudStatusLabel_->setStyleSheet(QStringLiteral("color: #8E9297; font-size: 11px; background: transparent;"));
        }
    }

    // Update advanced action buttons text
    if (manualRecBtn_) {
        manualRecBtn_->setText(status.recording.active ? QStringLiteral("停止手动录轨")
                                                       : QStringLiteral("手动开始录轨"));
    }
    if (mockToggleBtn_) {
        mockToggleBtn_->setText(status.mockActive ? QStringLiteral("停止模拟测试")
                                                  : QStringLiteral("模拟 4 人测试"));
    }
    if (openWebSettingsBtn_) {
        const bool webRun = actions_.onIsWebAppRunning && actions_.onIsWebAppRunning();
        if (isCompanion) {
            openWebSettingsBtn_->setText(webRun ? QStringLiteral("录轨小号窗口运行中")
                                                : QStringLiteral("打开录轨小号窗口（独立账号）"));
        } else {
            openWebSettingsBtn_->setText(webRun ? QStringLiteral("OOPZ 网页版运行中")
                                                : QStringLiteral("打开 OOPZ 网页版窗口"));
        }
    }

    // Rebuild card list ONLY if member order/set changed (prevents layout jitter)
    std::vector<std::string> nextOrder;
    nextOrder.reserve(members.size());
    for (const auto& m : members) nextOrder.push_back(m.id);

    if (nextOrder != renderedMemberOrder_) {
        // Remove cards for members who left
        for (auto it = cardWidgets_.begin(); it != cardWidgets_.end();) {
            if (std::find(nextOrder.begin(), nextOrder.end(), it->first) == nextOrder.end()) {
                memberListLayout_->removeWidget(it->second);
                it->second->deleteLater();
                it = cardWidgets_.erase(it);
            } else {
                ++it;
            }
        }

        // Remove stretch at the end temporarily
        if (memberListLayout_->count() > 0) {
            QLayoutItem* last = memberListLayout_->itemAt(memberListLayout_->count() - 1);
            if (last && last->spacerItem()) {
                memberListLayout_->takeAt(memberListLayout_->count() - 1);
                delete last;
            }
        }

        // Insert/reorder cards cleanly
        for (size_t i = 0; i < nextOrder.size(); ++i) {
            const std::string& id = nextOrder[i];
            MemberCardWidget* card = nullptr;
            auto it = cardWidgets_.find(id);
            if (it == cardWidgets_.end()) {
                card = new MemberCardWidget(id, avatarLoader_, memberListContainer_);
                connect(card, &MemberCardWidget::MuteToggled, this,
                        [this](const QString& mid, bool nextMuted) {
                            if (hub_) hub_->SetMemberMuted(mid.toStdString(), nextMuted);
                        });
                cardWidgets_[id] = card;
            } else {
                card = it->second;
                memberListLayout_->removeWidget(card);
            }
            memberListLayout_->insertWidget(static_cast<int>(i), card);
        }

        memberListLayout_->addStretch(1);
        renderedMemberOrder_ = std::move(nextOrder);
    }

    // Update each card in-place (20Hz smooth VU + talking ring)
    for (size_t i = 0; i < members.size(); ++i) {
        const auto& m = members[i];
        auto it = cardWidgets_.find(m.id);
        if (it != cardWidgets_.end() && it->second) {
            // OBS track number matches ObsAutoTrackSync (idx 0 -> Track 2, idx 1 -> Track 3, ..., capped at 6)
            const int trackNum = std::min<int>(static_cast<int>(i) + 2, 6);
            it->second->UpdateState(m, trackNum);
        }
    }
}

void OopzDockWidget::OnSyncTick() {
    if (!obsReady_ || !autoSync_) return;
    autoSync_->SyncTick();
}

} // namespace oopz
