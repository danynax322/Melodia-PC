#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <QDialog>
#include <QTabWidget>
#include <QSlider>
#include <QComboBox>
#include <QLineEdit>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QColor>
#include <QList>
#include <QMap>
#include <QVector>
#include <QGraphicsOpacityEffect>

struct AppSettings {
    // Токены дизайн-системы Melodia
    QString presetName = "Сакура";
    QString themePath = "themes/cyberpunk_neon.qss";
    QColor bgColor = QColor("#1a1326");      // --bg
    QColor textColor = QColor("#f3eaff");    // --tx
    QColor accentColor = QColor("#ff8fb1");  // --ac
    int panelOpacity = 72;                   // --op (35..98%)
    int panelRadius = 14;                    // --r  (6..26px)
    int vignetteIntensity = 35;              // --dim (0..90%)
    int windowOpacity = 96;                  // 0..100%
    bool transparentWindowBg = false;        // Полная прозрачность фона окна (сквозной рабочий стол)
    int windowWidth = 1372;                  // Пресет ширины окна
    int windowHeight = 757;                  // Пресет высоты окна
    int glowIntensity = 65;                  // --glow (0..100%)
    int borderOpacity = 28;                  // --border (0..80%)
    int fontSizeMode = 1;                    // 0 = Малый (9pt), 1 = Средний (10pt), 2 = Крупный (11pt)
    int repeatMode = 0;                      // 0 = Выкл, 1 = Весь плейлист, 2 = Один трек
    bool shuffleEnabled = false;

    QString fontFamily = "Segoe UI";
    QString wallpaperPath = "";

    // Аудио и 10-полосный эквалайзер (32Hz..16kHz в дБ: -12..+12)
    int volume = 80;
    int bassGain = 100;
    int midGain = 100;
    int trebleGain = 100;
    QString eqPresetName = "Flat";
    int eqPreampDb = 0;
    QVector<int> eqBandsDb = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    QMap<QString, QVector<int>> customEqPresets;

    // Музыкальные сервисы
    QString yandexToken;
    QString spotifyClientId;
    QString spotifyClientSecret;
    bool directStreamResolver = true;

    // Профиль пользователя и Discord Rich Presence
    QString userNickname = "Melodia Listener";
    QString userStatusText = "В потоке музыки • WASAPI x64";
    QString userAvatarPath = "";

    bool discordRpcEnabled = true;
    QString discordClientId = "1219384756102938475";
    bool autoStartWindows = false;
    bool closeToTray = true;
    bool trayNotifications = true;
};

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(
        AppSettings* settings,
        const QStringList& availableFonts,
        QWidget* parent = nullptr,
        int initialTab = 0
    );

    void setCurrentTab(int index);
    static QPixmap createCircularAvatarPixmap(const QString& imagePath, int size, const QColor& borderColor);
    static bool isWindowsAutoStartEnabled();
    static void setWindowsAutoStartEnabled(bool enabled);

signals:
    void appearanceChanged();
    void windowOpacityChanged(int opacity);
    void windowOpacitySaved();
    void windowResolutionChanged(int width, int height);
    void reloadPluginsRequested();
    void eqChanged(int bass, int mid, int treble);
    void eq10BandChanged();
    void yandexAuthRequested(const QString& token);
    void yandexBrowserLoginRequested();
    void spotifyAuthRequested(const QString& clientId, const QString& clientSecret);
    void discordConfigChanged(bool enabled, const QString& clientId);
    void userProfileChanged();

public slots:
    void setAuthStatusText(const QString& status);
    void animateClose();

protected:
    void showEvent(QShowEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    void setupUi(const QStringList& availableFonts, int initialTab);
    void scheduleAppearanceUpdate();
    void exportThemeToJson();
    void importThemeFromJson();
    void syncAppearanceControlsFromSettings();
    QWidget* createAppearanceTab(const QStringList& availableFonts);
    QWidget* createAccountsTab();
    QWidget* createAudioEqTab();
    QWidget* createIntegrationsTab();
    void updateSwatchSelection();
    void applyEqPresetVector(const QString& presetName, const QVector<int>& vals);
    void rebuildEqPresetButtons();

    AppSettings* m_settings;
    QPoint m_dragPos;
    QWidget* m_card = nullptr;
    QTabWidget* m_tabs = nullptr;
    QGraphicsOpacityEffect* m_cardOpacity = nullptr;
    QTimer* m_appearanceDebounceTimer = nullptr;
    QTimer* m_windowOpacityDebounceTimer = nullptr;
    bool m_closingAnimated = false;

    QList<QPushButton*> m_accentSwatchButtons;
    QList<QPushButton*> m_bgSwatchButtons;

    // Элементы вкладки Оформление
    QLabel* m_authStatusLabel = nullptr;
    QLineEdit* m_wallpaperEdit = nullptr;
    QSlider* m_panelOpacitySlider = nullptr;
    QLabel* m_panelOpacityValLabel = nullptr;
    QSlider* m_radiusSlider = nullptr;
    QLabel* m_radiusValLabel = nullptr;
    QSlider* m_vignetteSlider = nullptr;
    QLabel* m_vignetteValLabel = nullptr;
    QCheckBox* m_transparentBgCheck = nullptr;
    QComboBox* m_resolutionCombo = nullptr;
    QSlider* m_opacitySlider = nullptr;
    QLabel* m_opacityValLabel = nullptr;
    QSlider* m_glowSlider = nullptr;
    QLabel* m_glowValLabel = nullptr;
    QSlider* m_borderSlider = nullptr;
    QLabel* m_borderValLabel = nullptr;
    QComboBox* m_fontCombo = nullptr;
    QComboBox* m_fontSizeCombo = nullptr;

    // Элементы вкладки Источники
    QLineEdit* m_yandexTokenEdit = nullptr;
    QLineEdit* m_spotifyIdEdit = nullptr;
    QLineEdit* m_spotifySecretEdit = nullptr;

    // Элементы 10-полосного эквалайзера
    QVector<QSlider*> m_eqBandSliders;
    QVector<QLabel*> m_eqBandValueLabels;
    QSlider* m_preampSlider = nullptr;
    QLabel* m_preampValueLabel = nullptr;
    QComboBox* m_customPresetsCombo = nullptr;

    // Элементы вкладки Профиль и Discord RPC
    QLabel* m_avatarPreviewLabel = nullptr;
    QLineEdit* m_nicknameEdit = nullptr;
    QLineEdit* m_statusTextEdit = nullptr;
    QCheckBox* m_discordEnableCheck = nullptr;
    QLineEdit* m_discordIdEdit = nullptr;
    QCheckBox* m_autoStartCheck = nullptr;
    QCheckBox* m_closeToTrayCheck = nullptr;
    QCheckBox* m_trayNotifyCheck = nullptr;
};
