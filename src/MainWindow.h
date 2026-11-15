#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <QMainWindow>
#include <QSplitter>
#include <QListWidget>
#include <QPushButton>
#include <QToolButton>
#include <QSlider>
#include <QComboBox>
#include <QLineEdit>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTimer>
#include <QSystemTrayIcon>
#include <QPixmap>
#include <QList>
#include <QGraphicsOpacityEffect>
#include <QGraphicsDropShadowEffect>
#include <QPropertyAnimation>
#include <functional>
#include <atomic>
#include <cstdint>

#pragma push_macro("slots")
#undef slots
#include <pybind11/embed.h>
#pragma pop_macro("slots")

#include "SettingsDialog.h"
#include "TrackRowWidget.h"

namespace py = pybind11;

class VisualizerWidget : public QWidget {
    Q_OBJECT
public:
    explicit VisualizerWidget(QWidget* parent = nullptr);
    void setAccentColor(const QColor& c);
    void updateSpectrum();
    void clearSpectrum();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    float m_bins[32] = {0.0f};
    QColor m_accent = QColor("#ff8fb1");
};

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(bool startMinimized = false, QWidget* parent = nullptr);
    ~MainWindow() override;

    bool shouldStartHiddenInTray() const { return m_settings.closeToTray; }

    static double relativeLuminance(const QColor& c);
    static QColor ensureReadableTextColor(const QColor& bg, const QColor& preferredTx);
    static QColor contrastColorForFill(const QColor& fill);
    static QPixmap createTintedPlayPauseIcon(bool isPause, const QColor& iconColor);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private slots:
    void onSelectServiceTab(const QString& service);
    void onTriggerWaveStream(const QString& waveFilter);
    void onToggleMergeLibrary(bool merged);
    void onSmartShuffleClicked();
    void onToggleDeckShuffle(bool checked);
    void onCycleRepeatMode();
    void onToggleDebugConsole();
    void onPlaylistClicked(QListWidgetItem* item);
    void onTrackItemClicked(QListWidgetItem* item);
    void onSearchTextEdited(const QString& query);
    void onTriggerGlobalSearch();
    void onPlayPauseClicked();
    void onStopClicked();
    void onNextTrackClicked();
    void onPrevTrackClicked();
    void onTrackFinishedAutoAdvance();
    void onOpenSettingsModal(int initialTab = 0);
    void onMinimizeToTaskbar();
    void onMinimizeToTray();
    void onRestoreFromTrayOrTaskbar();
    void onToggleMaximize();
    void onEngineStateTick();

    // Действия над треками
    void onTrackLikeRequested(const TrackItemData& track, const QString& targetService);
    void onHeartContextMenu(const TrackItemData& track, const QPoint& globalPos);
    void onAddToPlaylistMenu(const TrackItemData& track, const QPoint& globalPos);
    void onStartTrackRadio(const TrackItemData& track);
    void onTrackListContextMenu(const QPoint& pos);

    // Слоты сигналов из SettingsDialog
    void applyVisualCustomization();
    void onWindowOpacityChanged(int opacity);
    void onWindowResolutionChanged(int width, int height);
    void onReloadPluginsRequested();
    void onEqUpdated(int bass, int mid, int treble);
    void onEq10BandUpdated();
    void onYandexAuth(const QString& token);
    void onYandexBrowserLogin();
    void onSpotifyAuth(const QString& clientId, const QString& clientSecret);
    void onDiscordConfigUpdated(bool enabled, const QString& clientId);
    void updateTopProfileBadge();

private:
    void setupFramelessWindow();
    void applyWin11DwmAttributes();
    void loadBundledFonts();
    void setupUi();
    QWidget* createRightEdgeBar();
    void setupSystemTray();
    void loadServiceData(const QString& service, const QString& playlistId = "liked");
    void refreshSidebarPlaylistsAsync();
    void populateTrackList(const QList<TrackItemData>& tracks, const QString& headerCaption = "");
    void animateTrackListTransition();
    QList<TrackItemData> parsePyTrackList(const py::list& pyTracks);
    py::dict trackDataToPyDict(const TrackItemData& t);
    int computeNextTrackRow();
    void playTrackAtRow(int row);
    void prefetchTrackAtRow(int targetRow);
    void prefetchNextTrackInQueue(int currentRow);
    void animateWindowFadeOutAndRun(const std::function<void()>& afterFadeAction);
    void updateActiveTrackVisuals();
    void updateRepeatButtonVisual();
    void setPlaybackStatusText(const QString& text);
    void applyLogarithmicVolume(int sliderVal);
    void animateTopTabIndicator(QWidget* targetTab);
    void appendDebugLog(const QString& line);
    void pollPythonDebugLogs();
    void showStatusToast(const QString& message);
    void positionToastLabel();
    void saveSettingsToDisk();
    void loadSettingsFromDisk();

    // Настройки и состояние
    AppSettings m_settings;
    QColor m_effectiveTextColor = QColor("#f3eaff");
    QStringList m_loadedFontFamilies;
    QPixmap m_wallpaperPixmap;
    QString m_activeService = "Yandex";
    QString m_activePlaylistId = "liked";
    bool m_isMergedLibrary = false;

    std::atomic<bool> m_isLoadingTrack{false};
    bool m_hasStartedPlaying = false;
    qint64 m_trackStartTimestampMs = 0;
    qint64 m_loadingStartTimestampMs = 0;
    bool m_isPaused = false;
    uint32_t m_lastRustState = 0;
    float m_animPhase = 0.0f;

    bool m_dragging = false;
    QPoint m_dragOffset;
    bool m_startMinimized = false;
    bool m_isWindowFading = false;
    bool m_forceQuit = false;
    QPropertyAnimation* m_windowFadeAnim = nullptr;

    TrackItemData m_currentTrack;
    bool m_hasCurrentTrack = false;
    bool m_nextTrackPrefetched = false;
    int m_prefetchedRow = -1;
    QString m_prefetchedUrl;
    int m_plannedShuffleNextRow = -1;
    std::atomic<uint64_t> m_playRequestId{0};
    std::atomic<uint64_t> m_viewRequestId{0};
    std::atomic<uint64_t> m_playlistRequestId{0};

    // Виджеты
    QWidget* m_backdropDimmer = nullptr;
    QGraphicsOpacityEffect* m_dimmerOpacity = nullptr;
    QWidget* m_topGlassBar = nullptr;
    QWidget* m_topTabIndicator = nullptr;
    QPushButton* m_tabYandexBtn = nullptr;
    QPushButton* m_tabSpotifyBtn = nullptr;
    QPushButton* m_tabLocalBtn = nullptr;
    QPushButton* m_waveAllBtn = nullptr;
    QPushButton* m_waveYmBtn = nullptr;
    QPushButton* m_waveSpBtn = nullptr;
    QPushButton* m_mergeLibraryBtn = nullptr;
    QPushButton* m_smartShuffleBtn = nullptr;
    QToolButton* m_rightMergeBtn = nullptr;
    QToolButton* m_consoleToggleBtn = nullptr;
    QToolButton* m_edgeGearBtn = nullptr;

    QLabel* m_topAvatarLabel = nullptr;
    QPushButton* m_topNicknameBtn = nullptr;

    QLineEdit* m_searchEdit = nullptr;
    QComboBox* m_searchScopeCombo = nullptr;
    QPushButton* m_globalSearchBtn = nullptr;
    QTimer* m_searchDebounceTimer = nullptr;

    QSplitter* m_mainSplitter = nullptr;
    QWidget* m_leftGlassPane = nullptr;
    QWidget* m_rightGlassPane = nullptr;
    QLabel* m_trackListHeaderLabel = nullptr;
    QListWidget* m_playlistWidget = nullptr;
    QListWidget* m_trackListWidget = nullptr;
    QWidget* m_emptyStateWidget = nullptr;

    QLabel* m_nowPlayingCover = nullptr;
    QLabel* m_nowPlayingTitle = nullptr;
    QLabel* m_nowPlayingServiceBadge = nullptr;
    QLabel* m_playbackStatusLabel = nullptr;
    QToolButton* m_deckShuffleBtn = nullptr;
    QToolButton* m_repeatBtn = nullptr;
    QToolButton* m_deckHeartBtn = nullptr;
    QToolButton* m_deckPlusBtn = nullptr;
    QToolButton* m_deckRadioBtn = nullptr;
    QPushButton* m_btnPlayPause = nullptr;
    QGraphicsDropShadowEffect* m_playBtnGlow = nullptr;

    QLabel* m_toastLabel = nullptr;
    QGraphicsOpacityEffect* m_toastOpacity = nullptr;
    QTimer* m_toastHideTimer = nullptr;

    QWidget* m_debugConsolePanel = nullptr;
    QPlainTextEdit* m_debugLogView = nullptr;
    int m_logPollCounter = 0;

    VisualizerWidget* m_visualizer = nullptr;
    QSlider* m_volumeSlider = nullptr;
    QLabel* m_volumePctLabel = nullptr;
    QTimer* m_spectrumTimer = nullptr;
    QSystemTrayIcon* m_trayIcon = nullptr;

    // Мост Python
    py::module_ m_pyMusicModule;
    py::object m_pyServiceManager;
};
