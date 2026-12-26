#pragma once

#include "config/ConfigManager.h"
#include "core/MemberAudioHub.h"
#include "obs/ObsAutoTrackSync.h"
#include "obs/OopzSources.h"
#include "ui/AvatarLoader.h"
#include "ui/MemberCardWidget.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace oopz {

class OopzDockWidget : public QWidget {
    Q_OBJECT
public:
    OopzDockWidget(MemberAudioHub* hub, ConfigManager* config,
                   ObsAutoTrackSync* autoSync, SettingsHostActions actions,
                   QWidget* parent = nullptr);
    ~OopzDockWidget() override;

    void SetObsReady(bool ready);
    void Shutdown();

private:
    void BuildUi();
    QWidget* BuildStatusPage();
    QWidget* BuildSettingsPage();
    void SwitchTab(int index);
    void LoadSettingsToControls();
    void SaveSettingsFromControls();
    void RefreshProcessList();

    void OnUiTick();
    void OnSyncTick();

    MemberAudioHub* hub_ = nullptr;
    ConfigManager* config_ = nullptr;
    ObsAutoTrackSync* autoSync_ = nullptr;
    SettingsHostActions actions_;
    bool obsReady_ = false;
    bool loadingSettings_ = false;

    AvatarLoader* avatarLoader_ = nullptr;
    QTimer* uiTimer_ = nullptr;
    QTimer* syncTimer_ = nullptr;

    // Header
    QPushButton* tabStatusBtn_ = nullptr;
    QPushButton* tabSettingsBtn_ = nullptr;
    QLabel* statusDot_ = nullptr;
    QLabel* statusBadgeText_ = nullptr;
    QStackedWidget* pages_ = nullptr;

    // Status page
    QLabel* channelTitleLabel_ = nullptr;
    QPushButton* quickWebBtn_ = nullptr;
    QPushButton* quickFolderBtn_ = nullptr;
    QVBoxLayout* memberListLayout_ = nullptr;
    QWidget* memberListContainer_ = nullptr;
    QLabel* hintBanner_ = nullptr;

    std::vector<std::string> renderedMemberOrder_;
    std::map<std::string, MemberCardWidget*> cardWidgets_;
    QString lastStatusDotColor_;
    QString lastStatusBadgeText_;
    QString lastChannelTitleText_;

    // Essential settings
    QComboBox* modeCombo_ = nullptr;
    QComboBox* formatCombo_ = nullptr;
    QCheckBox* autoLaunchWebCheck_ = nullptr;
    QCheckBox* syncRecCheck_ = nullptr;
    QPushButton* openWebSettingsBtn_ = nullptr;

    // Collapsible advanced settings
    QPushButton* advToggleBtn_ = nullptr;
    QWidget* advPanel_ = nullptr;
    QCheckBox* companionMinCheck_ = nullptr;
    QCheckBox* webMutePageCheck_ = nullptr;
    QCheckBox* assignTrack1Check_ = nullptr;
    QCheckBox* autoEnableOverlayCheck_ = nullptr;
    QCheckBox* autoHideOverlayCheck_ = nullptr;
    QComboBox* processCombo_ = nullptr;
    QSpinBox* portSpin_ = nullptr;
    QLineEdit* selfNameEdit_ = nullptr;
    QComboBox* overlapCombo_ = nullptr;
    QSpinBox* tailHoldSpin_ = nullptr;
    QSpinBox* lookaheadSpin_ = nullptr;
    QComboBox* channelsCombo_ = nullptr;
    QCheckBox* followDirCheck_ = nullptr;
    QLineEdit* customDirEdit_ = nullptr;
    QCheckBox* exportSrtCheck_ = nullptr;
    QCheckBox* exportAudacityCheck_ = nullptr;
    QCheckBox* exportJsonCheck_ = nullptr;
    QCheckBox* writeChaptersCheck_ = nullptr;

    // Cloud Account / Token API controls (inside Advanced)
    QCheckBox* cloudEnableCheck_ = nullptr;
    QComboBox* cloudAuthModeCombo_ = nullptr;
    QWidget* cloudPasswordBox_ = nullptr;
    QLineEdit* cloudPhoneEdit_ = nullptr;
    QLineEdit* cloudPasswordEdit_ = nullptr;
    QPushButton* cloudLoginBtn_ = nullptr;
    QWidget* cloudTokenBox_ = nullptr;
    QLineEdit* cloudTokenEdit_ = nullptr;
    QLineEdit* cloudUidEdit_ = nullptr;
    QLineEdit* cloudDeviceIdEdit_ = nullptr;
    QLineEdit* cloudBaseUrlEdit_ = nullptr;
    QLineEdit* cloudPrivateKeyEdit_ = nullptr;
    QPushButton* cloudTokenConnectBtn_ = nullptr;
    QPushButton* cloudClearBtn_ = nullptr;
    QLabel* cloudStatusLabel_ = nullptr;

    QPushButton* manualRecBtn_ = nullptr;
    QPushButton* mockToggleBtn_ = nullptr;
};

} // namespace oopz
