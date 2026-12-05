#pragma once

#include <optional>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <QMainWindow>
#include <QButtonGroup>
#include <QSplitter>
#include <QStackedWidget>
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
#include <QMap>
#include <QSet>
#include <QQueue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QGraphicsOpacityEffect>
#include <QGraphicsDropShadowEffect>
#include <QPropertyAnimation>
#include <atomic>
#include <cstdint>
#include <functional>

#pragma push_macro("slots")
#undef slots
#include <pybind11/embed.h>
#pragma pop_macro("slots")

#include "SettingsDialog.h"
#include "TrackRowWidget.h"
#include "PlaylistsViewWidget.h"
#include "PlaybackManager.h"
#include "SpotifySoloistSession.h"
#include "SpotifySoloistPlugin.h"

namespace py = pybind11;

class HomePage;
class Onboarding;

class MainWindow : public QMainWindow {
    Q_OBJECT
    friend class WaveNavigationTest;

public:
    explicit MainWindow(bool startMinimized = false, QWidget* parent = nullptr);
    ~MainWindow() override;

    bool launchesOnboarding() const { return m_launchOnboarding; }
    bool shouldStartHiddenInTray() const { return m_settings.closeToTray; }

    static double relativeLuminance(const QColor& c);
    static QColor ensureReadableTextColor(const QColor& bg, const QColor& preferredTx);
    static QColor contrastColorForFill(const QColor& fill);
    static QPixmap createTintedPlayPauseIcon(bool isPause, const QColor& iconColor);
    static QString formatTimeMmSs(uint64_t ms);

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
    void onOpenPlaylistsTab();
    void onShowHome();
    void onShowWave();
    void onTriggerWaveStream(const QString& source);
    void onSwitchPlaybackSource(const QString& targetService);
    void onOpenLibraryTransferDialog();
    void onToggleMergeLibrary(bool merged);
    void onSmartShuffleClicked();
    void onToggleDeckShuffle(bool checked);
    void onCycleRepeatMode();
    void onToggleDebugConsole();
    void onPlaylistClicked(QListWidgetItem* item);
    void onTrackItemClicked(QListWidgetItem* item);
    void onTrackListScrolled(int value);
    void onSearchTextEdited(const QString& query);
    void onTriggerGlobalSearch();
    void onPlayPauseClicked();
    void onStopClicked();
    void onNextTrackClicked();
    void onPrevTrackClicked();
    void onTrackFinishedAutoAdvance();
    void onOpenSettingsModal(int initialTab = 0);
    void onCloseEmbeddedSettings();
    void onMinimizeToTaskbar();
    void onMinimizeToTray();
    void onRestoreFromTrayOrTaskbar();
    void onToggleMaximize();
    void onVisualAnimationTick();
    void onEngineStateTick();

    // Действия над треками и плейлистами
    void onTrackLikeRequested(const TrackItemData& track, const QString& targetService);
    void onHeartContextMenu(const TrackItemData& track, const QPoint& globalPos);
    void onAddToPlaylistMenu(const TrackItemData& track, const QPoint& globalPos);
    void onAddEntirePlaylistMenu(const QList<TrackItemData>& tracks, const QString& defaultTitle, const QPoint& globalPos);
    void onStartTrackRadio(const TrackItemData& track);
    void onDownloadTrackRequested(const TrackItemData& track);
    void onDownloadEntirePlaylistRequested(const QList<TrackItemData>& tracks, const QString& playlistTitle);
    void onTrackListContextMenu(const QPoint& pos);

    // Слоты для вкладки «Плейлисты»
    void onSearchSpotifyPlaylists(const QString& queryOrUrl);
    void onReloadAllLibraryPlaylists();
    void onOpenCustomPlaylistTracks(const PlaylistCardData& playlist);

    // Слоты сигналов из встроенных настроек
    void applyVisualCustomization();
    void onWindowOpacityChanged(int opacity);
    void onWindowResolutionChanged(int width, int height);
    void onReloadPluginsRequested();
    void onPluginToggled(const QString& pluginName, bool enabled);
    void onGistUploadRequested(const QString& token, const QString& gistId);
    void onGistDownloadRequested(const QString& token, const QString& gistId);
    void onEqUpdated(int bass, int mid, int treble);
    void onEq10BandUpdated();
    void onYandexAuth(const QString& token);
    void onYandexBrowserLogin();
    void onSpotifySyncRequested();
    void onYandexSyncRequested();
    void onGithubCheckRequested(const QString& token);
    void onDiscordConfigUpdated(bool enabled, const QString& clientId);
    void updateTopProfileBadge();

private:
    void syncServiceLibrary(const QString& service);
    void authorizeSpotifyCatalog();
    void openCatalogEntity(const QVariantMap& entity);
    void showCatalogItems(const QVariantList& items, bool compact = false);
    void fetchCatalogImage(const QUrl& imageUrl, bool allowRetry);
    void loadCatalogImage(const QString& url, std::optional<uint64_t> viewRequestId,
                          const std::function<void(const QPixmap&)>& apply);
    void setupFramelessWindow();
    void applyWin11DwmAttributes();
    void loadBundledFonts();
    void setupUi();
    bool m_launchOnboarding = false;
    void startOnboarding();
    QWidget* createRightEdgeBar();
    void setupSystemTray();
    void closeEmbeddedSettingsIfOpen();
    void renderWave();
    void requestWave(const QString& source, bool restart);
    void loadServiceData(const QString& service, const QString& playlistId = "liked", bool forceRefresh = false);
    void refreshSidebarPlaylistsAsync();
    void populateTrackList(const QList<TrackItemData>& tracks, const QString& headerCaption = "",
                           bool showPlaylistToolbar = false, bool keepSettingsOpen = false, bool artistPreview = false);
    void applyCatalogTrackLayout();
    void appendNextTrackPage(int batchSize = 70, bool selectActive = true);
    void scheduleLazyCoverLoadForRange(int startRow, int endRow);
    void pumpLazyCoverQueue();
    void animatePageTransition();
    void syncNavigationHighlight(bool animated = true);
    QList<TrackItemData> parsePyTrackList(const py::list& pyTracks);
    py::dict trackDataToPyDict(const TrackItemData& t);
    int computeNextQueueIndex();
    void playTrackFromQueue(int queueIndex);
    void playTrackAtRow(int row);
    void prefetchTrackInQueue(int targetQueueIndex);
    void prefetchNextTrackInQueue(int currentQueueIndex);
    void syncPlayPauseButtons(bool isPlayingOrBuffering);
    void updateActiveTrackVisuals();
    void updateRepeatButtonVisual();
    void setPlaybackStatusText(const QString& text);
    void applyLogarithmicVolume(int sliderVal);
    void animateWindowFadeOutAndRun(const std::function<void()>& afterFadeAction);
    void appendDebugLog(const QString& line);
    void pollPythonDebugLogs();
    void showStatusToast(const QString& message);
    void positionToastLabel();
    void saveSettingsToDisk();
    void loadSettingsFromDisk();
    void applyTargetWindowSize(int reqWidth, int reqHeight, bool saveAfterApply);
    void logWindowGeometryDiagnostics(const QString& stage, int reqW, int reqH);
    void resolveNativePlayback(const TrackItemData& track, uint64_t requestId, bool refresh = false);
    void handleNativePlaybackFailure(const QString& message, uint64_t positionMs = 0);
    void requestUnifiedSeekMs(uint64_t targetMs);
    void applyConfirmedTrackToDeck(const TrackItemData& tr);
    void updateNowPlayingCover(const TrackItemData& tr);
    void syncSourceSwitcherButtons(const QString& activeService);

    AppSettings m_settings;
    bool m_reduceMotion = false;
    QColor m_effectiveTextColor = QColor("#f3eaff");
    QStringList m_loadedFontFamilies;
    QPixmap m_wallpaperPixmap;
    QString m_activeService = "Spotify";
    QString m_preferredPlaybackSource = "Auto";
    QString m_activePlaylistId = "liked";
    bool m_isMergedLibrary = false;

    QMap<QString, QList<TrackItemData>> m_tabTrackCache;
    QList<TrackItemData> m_allLoadedTracks;
    QList<TrackItemData> m_displayedTracks;
    int m_renderedTrackCount = 0;
    bool m_isRemoteSearchActive = false;
    QString m_currentHeaderPlaylistTitle;

    // Независимая очередь воспроизведения (не обрывается при переключении вкладок и поиске)
    QList<TrackItemData> m_playQueue;
    int m_playQueueIndex = -1;
    QList<TrackItemData> m_waveTracks;
    QString m_waveSource = "All";
    bool m_showingWave = false;
    bool m_playingWave = false;
    bool m_loadingWave = false;
    bool m_waitingForWave = false;
    QString m_pendingWaveSource;

    // Встроенный PlaybackManager и плагины воспроизведения (C++20 / WinRT SMTC)
    PlaybackManager* m_playbackManager = nullptr;
    SpotifySoloistSession* m_soloistSession = nullptr;
    SpotifySoloistPlugin* m_spotifySoloist = nullptr;
    bool m_isPluginPlayback = false;
    bool m_loggedStartupLatency = false;
    uint64_t m_pluginPlayRequestId = 0;
    qint64 m_uiSeekIgnoreUntilMs = 0;
    uint64_t m_uiSeekTargetMs = 0;

    QNetworkAccessManager* m_catalogCoverNam = nullptr;
    QNetworkAccessManager* m_coverNam = nullptr;
    QQueue<int> m_pendingCoverRows;
    QSet<int> m_queuedOrLoadedCoverRows;
    int m_activeCoverDownloads = 0;

    std::atomic<bool> m_isLoadingTrack{false};
    bool m_hasStartedPlaying = false;
    qint64 m_trackStartTimestampMs = 0;
    qint64 m_loadingStartTimestampMs = 0;
    bool m_nativePlaybackRetried = false;
    uint64_t m_nativeResumePositionMs = 0;
    bool m_isPaused = false;
    bool m_isUserSeeking = false;
    uint32_t m_lastRustState = 0;
    float m_animPhase = 0.0f;

    bool m_dragging = false;
    QPoint m_dragOffset;
    bool m_startMinimized = false;
    bool m_isWindowFading = false;
    bool m_forceQuit = false;
    bool m_applyingWindowSize = false;
    bool m_windowShownOnce = false;
    QPropertyAnimation* m_windowFadeAnim = nullptr;
    int m_lastSettingsTab = 0;

    TrackItemData m_currentTrack;
    bool m_hasCurrentTrack = false;
    TrackItemData m_pendingPluginTrack;
    bool m_hasPendingPluginTrack = false;
    bool m_nextTrackPrefetched = false;
    int m_prefetchedQueueIndex = -1;
    QString m_prefetchedUrl;
    int m_plannedShuffleNextIndex = -1;
    std::atomic<uint64_t> m_playRequestId{0};
    std::atomic<uint64_t> m_viewRequestId{0};
    std::atomic<uint64_t> m_playlistRequestId{0};
    std::atomic<uint64_t> m_coverRequestId{0};

    QWidget* m_headerNavigation = nullptr;
    QWidget* m_navigationHighlight = nullptr;
    QWidget* m_pageTransition = nullptr;
    QWidget* m_headerSearch = nullptr;
    QWidget* m_topGlassBar = nullptr;
    QPushButton* m_tabYandexBtn = nullptr;
    QPushButton* m_tabSpotifyBtn = nullptr;
    QPushButton* m_tabLocalBtn = nullptr;
    QPushButton* m_tabPlaylistsBtn = nullptr;
    QPushButton* m_srcSwitchSpotifyBtn = nullptr;
    QPushButton* m_srcSwitchYandexBtn = nullptr;
    QPushButton* m_mergeLibraryBtn = nullptr;
    QToolButton* m_consoleToggleBtn = nullptr;
    QToolButton* m_edgeGearBtn = nullptr;

    QPushButton* m_topNicknameBtn = nullptr;

    QLineEdit* m_searchEdit = nullptr;
    QComboBox* m_searchScopeCombo = nullptr;
    QPushButton* m_globalSearchBtn = nullptr;
    QTimer* m_searchDebounceTimer = nullptr;

    QSplitter* m_mainSplitter = nullptr;
    QWidget* m_leftGlassPane = nullptr;
    QWidget* m_rightGlassPane = nullptr;
    QStackedWidget* m_centerStack = nullptr;
    HomePage* m_homePage = nullptr;
    Onboarding* m_onboarding = nullptr;
    QLabel* m_trackListHeaderLabel = nullptr;
    QButtonGroup* m_catalogCategories = nullptr;
    QPushButton* m_artistTrackToggle = nullptr;
    QPushButton* m_artistAlbumToggle = nullptr;
    QVariantList m_artistAlbums;
    bool m_artistAlbumsExpanded = false;
    bool m_artistPreview = false;
    QWidget* m_catalogBar = nullptr;
    QWidget* m_catalogProfile = nullptr;
    QWidget* m_catalogSpace = nullptr;
    QLabel* m_catalogMessage = nullptr;
    QLabel* m_catalogAvatar = nullptr;
    QLabel* m_catalogName = nullptr;
    QPushButton* m_catalogBio = nullptr;
    QStringList m_catalogEntityKey;
    uint64_t m_catalogEntityView = 0;
    QHash<QString, QList<std::function<void(const QPixmap&)>>> m_catalogImageRequests;
    QListWidget* m_catalogItems = nullptr;
    QPushButton* m_catalogBack = nullptr;
    QString m_catalogKind = "track";
    QList<QVariantMap> m_catalogHistory;
    QStringList m_lastSearchKey;
    uint64_t m_lastSearchView = 0;
    QSet<QString> m_syncingLibraries;
    QWidget* m_playlistHeaderActions = nullptr;
    QListWidget* m_playlistWidget = nullptr;
    QWidget* m_libraryHeading = nullptr;
    QLabel* m_albumHeading = nullptr;
    QWidget* m_trackListLane = nullptr;
    QListWidget* m_trackListWidget = nullptr;
    QWidget* m_emptyStateWidget = nullptr;
    PlaylistsViewWidget* m_playlistsView = nullptr;
    SettingsDialog* m_settingsView = nullptr;

    QLabel* m_nowPlayingCover = nullptr;
    QStringList m_deckCoverIdentity;
    QLabel* m_nowPlayingTitle = nullptr;
    QLabel* m_nowPlayingServiceBadge = nullptr;
    QLabel* m_playbackStatusLabel = nullptr;
    QLabel* m_elapsedTimeLabel = nullptr;
    QSlider* m_seekSlider = nullptr;
    QLabel* m_totalTimeLabel = nullptr;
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

    bool m_consoleVisible = false;
    QWidget* m_debugConsolePanel = nullptr;
    QPlainTextEdit* m_debugLogView = nullptr;
    int m_logPollCounter = 0;

    QSlider* m_volumeSlider = nullptr;
    QLabel* m_volumePctLabel = nullptr;
    QTimer* m_visualTimer = nullptr;
    QTimer* m_spectrumTimer = nullptr;
    QSystemTrayIcon* m_trayIcon = nullptr;
    QAction* m_trayPlayPauseAction = nullptr;

    py::module_ m_pyMusicModule;
    py::object m_pyServiceManager;
};
