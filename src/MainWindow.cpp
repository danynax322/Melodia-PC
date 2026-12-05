#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "MainWindow.h"
#include "MelodiaComboBox.h"
#include "ModalPanel.h"
#include "HomePage.h"
#include "CoverImage.h"
#include "UiMotion.h"
#include "PaletteIcon.h"
#include "Onboarding.h"
#include <QTextBrowser>
#include <QSettings>
#include <QButtonGroup>
#include <QImageReader>
#include <QPixmapCache>
#include <QDialog>
#include <QSignalBlocker>
#include "RustAudioBridge.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QFileDialog>
#include <QFile>
#include <QSaveFile>
#include <QPointer>
#include <QDir>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QLinearGradient>
#include <QFontDatabase>
#include <QMenu>
#include <QAction>
#include <QAbstractItemView>
#include <QWindow>
#include <QMouseEvent>
#include <QScreen>
#include <QGuiApplication>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QCloseEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QApplication>
#include <QStyle>
#include <QMetaObject>
#include <QPair>
#include <QDateTime>
#include <QScrollBar>
#include <QNetworkRequest>
#include <QCryptographicHash>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QRandomGenerator>
#include <QShowEvent>
#include <QPropertyAnimation>
#include <QVariantAnimation>
#include <QAbstractScrollArea>
#include <QComboBox>
#include <QTabWidget>
#include <QSpinBox>
#include <QParallelAnimationGroup>
#include <QEasingCurve>
#include <cmath>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <dwmapi.h>
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#endif

// ==================== КОНТРАСТНОСТЬ И ИКОНКИ (БЕЗ std::max / std::min) ====================

double MainWindow::relativeLuminance(const QColor& c) {
    auto ch = [](double v) {
        return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * ch(c.redF()) + 0.7152 * ch(c.greenF()) + 0.0722 * ch(c.blueF());
}

QColor MainWindow::ensureReadableTextColor(const QColor& bg, const QColor& preferredTx) {
    double bgLum = relativeLuminance(bg);
    double txLum = relativeLuminance(preferredTx);
    double lighter = qMax(bgLum, txLum);
    double darker = qMin(bgLum, txLum);
    double contrast = (lighter + 0.05) / (darker + 0.05);
    if (contrast >= 4.5) {
        return preferredTx;
    }
    const double blackContrast = (bgLum + 0.05) / 0.05;
    const double whiteContrast = 1.05 / (bgLum + 0.05);
    return blackContrast >= whiteContrast ? QColor(Qt::black) : QColor(Qt::white);
}

QColor MainWindow::contrastColorForFill(const QColor& fill) {
    return ensureReadableTextColor(fill, Qt::white);
}

QPixmap MainWindow::createTintedPlayPauseIcon(bool isPause, const QColor& iconColor) {
    QPixmap px(18, 18);
    px.fill(Qt::transparent);
    QPainter p(&px);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(iconColor);

    if (isPause) {
        p.drawRoundedRect(4, 3, 3, 12, 1.2, 1.2);
        p.drawRoundedRect(11, 3, 3, 12, 1.2, 1.2);
    } else {
        QPainterPath path;
        path.moveTo(5, 3);
        path.lineTo(15, 9);
        path.lineTo(5, 15);
        path.closeSubpath();
        p.drawPath(path);
    }
    return px;
}

QString MainWindow::formatTimeMmSs(uint64_t ms) {
    uint64_t totalSec = ms / 1000ULL;
    uint64_t mins = totalSec / 60ULL;
    uint64_t secs = totalSec % 60ULL;
    return QString("%1:%2")
        .arg(mins, 2, 10, QChar('0'))
        .arg(secs, 2, 10, QChar('0'));
}

namespace {
class PageTransition final : public QWidget {
public:
    PageTransition(const QColor& color, QWidget* parent) : QWidget(parent), m_color(color) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void setColor(const QColor& color) {
        const int alpha = m_color.alpha();
        m_color = color;
        m_color.setAlpha(alpha);
    }

    int alpha() const { return m_color.alpha(); }

    void setAlpha(int alpha) {
        m_color.setAlpha(alpha);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), m_color);
    }

private:
    QColor m_color;
};

class NavigationHighlight final : public QWidget {
public:
    explicit NavigationHighlight(QWidget* parent) : QWidget(parent) {
        setObjectName("navigationHighlight");
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void select(QAbstractButton* button, bool animated) {
        const QRect bounds = button ? button->geometry() : m_bounds;
        const qreal opacity = button ? 1 : 0;
        if (m_target == button && m_targetBounds == bounds && !UiMotion::reduced()) return;
        m_target = button;
        m_targetBounds = bounds;
        if (!animated || UiMotion::reduced()) {
            UiMotion::stop(this, "navigation");
            updateState(bounds, opacity);
            return;
        }
        const QRect start = m_opacity > 0 ? m_bounds : bounds;
        const qreal startOpacity = m_opacity;
        UiMotion::animate(this, "navigation", 0.0, 1.0, 175,
            [this, start, bounds, startOpacity, opacity](const QVariant& value) {
                const qreal progress = value.toReal();
                const QPoint topLeft = (start.topLeft() * (1 - progress) + bounds.topLeft() * progress);
                const QPoint bottomRight = (start.bottomRight() * (1 - progress) + bounds.bottomRight() * progress);
                updateState(QRect(topLeft, bottomRight), startOpacity * (1 - progress) + opacity * progress);
            });
    }

    void setAppearance(const QColor& color, int radius) {
        m_color = color;
        m_radius = radius;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        auto color = m_color;
        color.setAlpha(qRound(m_opacity * 48));
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(rect()), m_radius, m_radius);
    }

private:
    void updateState(const QRect& bounds, qreal opacity) {
        m_bounds = bounds;
        m_opacity = opacity;
        setGeometry(bounds);
        setVisible(opacity > 0 && !bounds.isEmpty());
        update();
    }

    QPointer<QAbstractButton> m_target;
    QRect m_targetBounds;
    QRect m_bounds;
    QColor m_color;
    qreal m_opacity = 0;
    int m_radius = 10;
};

QJsonObject readSettingsObject(const QString& path) {
    QFile file(path);
    if (!file.open(QFile::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

QJsonObject savedProfile() {
    const auto local = readSettingsObject("config/settings.json");
    if (!local.isEmpty()) return local;
    const auto base = qEnvironmentVariable("APPDATA");
    return base.isEmpty() ? QJsonObject() : readSettingsObject(QDir(base).filePath("Melodia/config/settings.json"));
}
}

// ==================== MainWindow ====================

MainWindow::MainWindow(bool startMinimized, QWidget* parent) : QMainWindow(parent), m_startMinimized(startMinimized) {
    QSettings wizard("Melodia", "Melodia");
    const auto profile = savedProfile();
    const auto services = profile.value("services").toObject();
    const bool legacyProfile = profile.value("integrations").toObject().contains("user_nickname") &&
        services.contains("yandex_token") && services.contains("spotify_client_id");
    const bool needsOnboarding = profile.isEmpty() ||
        (!wizard.value("onboarding/complete", false).toBool() &&
         (wizard.contains("onboarding/stage") || !legacyProfile));
    m_launchOnboarding = needsOnboarding && !startMinimized;
    if (profile.isEmpty() && !wizard.contains("onboarding/stage")) wizard.remove("onboarding/complete");
    // Reserve the first step before background services can write a new settings file.
    if (needsOnboarding && !wizard.contains("onboarding/stage")) wizard.setValue("onboarding/stage", 0);
    setupFramelessWindow();
    loadSettingsFromDisk();
    if (qApp->property("previewOnboarding").toBool()) {
        m_settings.closeToTray = false;
        m_settings.discordRpcEnabled = false;
        m_settings.downloadFolder = QDir::current().filePath("downloads");
    }
    loadBundledFonts();

    m_coverNam = new QNetworkAccessManager(this);
    // Keep an open artist or album responsive while the library downloads its visible rows.
    m_catalogCoverNam = new QNetworkAccessManager(this);

    audio_init();
    onEq10BandUpdated();

    try {
        py::gil_scoped_acquire acquire;
        py::module_ sys = py::module_::import("sys");
        sys.attr("path").attr("append")("python_services");
        m_pyMusicModule = py::module_::import("music_services");
        m_pyServiceManager = m_pyMusicModule.attr("ServiceManager")();
        if (!m_settings.disabledPlugins.isEmpty()) {
            py::list disList;
            for (const QString& dp : m_settings.disabledPlugins) {
                disList.append(dp.toStdString());
            }
            m_pyServiceManager.attr("set_disabled_plugins")(disList);
        }
        m_pyServiceManager.attr("configure_discord")(
            m_settings.discordRpcEnabled,
            m_settings.discordClientId.toStdString(),
            m_settings.userNickname.toStdString(),
            m_settings.userStatusText.toStdString(),
            ""
        );
    } catch (const py::error_already_set& e) {
        qWarning("Ошибка инициализации Python: %s", e.what());
    } catch (const std::exception& e) {
        qWarning("Стандартное исключение при инициализации Python: %s", e.what());
    }

    m_soloistSession = new SpotifySoloistSession(this);
    setupUi();
    for (auto* view : findChildren<QAbstractItemView*>()) {
        view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    }
    if (!m_launchOnboarding) setupSystemTray();
    applyWin11DwmAttributes();
    applyVisualCustomization();
    applyLogarithmicVolume(m_settings.volume);
    applyTargetWindowSize(m_settings.windowWidth, m_settings.windowHeight, false);

    m_playbackManager = new PlaybackManager(this);
    const auto syncSpotifyVolume = [this](int volPct) {
        int clampedPct = qBound(0, volPct, 100);
        if (m_volumePctLabel) {
            m_volumePctLabel->setText(QString("%1%").arg(clampedPct));
        }
        if (m_volumeSlider && !m_volumeSlider->isSliderDown()) {
            int targetSlider = clampedPct * 10;
            if (std::abs(m_volumeSlider->value() - targetSlider) >= 10) {
                m_volumeSlider->blockSignals(true);
                m_volumeSlider->setValue(targetSlider);
                m_volumeSlider->blockSignals(false);
                m_settings.volume = targetSlider;
            }
        }
    };
    const int initialVolume = qBound(0, qRound(m_settings.volume / 10.0), 100);
    m_spotifySoloist = new SpotifySoloistPlugin([dataDirectory = m_soloistSession->dataDirectory()](const QJsonArray& commands) -> QJsonObject {
        try {
            py::gil_scoped_acquire acquire;
            const auto message = QJsonDocument(commands).toJson(QJsonDocument::Compact);
            const auto response = py::module_::import("spotify_soloist")
                .attr("exchange")(message.toStdString(), dataDirectory.toStdString());
            const auto json = py::module_::import("json").attr("dumps")(response).cast<std::string>();
            return QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
        } catch (const std::exception&) {
            return {};
        }
    }, m_playbackManager);
    m_spotifySoloist->setVolumePercent(initialVolume);
    connect(m_spotifySoloist, &SpotifySoloistPlugin::volumeSynced, this, syncSpotifyVolume);
    m_playbackManager->registerPlugin(m_spotifySoloist);
    connect(m_spotifySoloist, &SpotifySoloistPlugin::externalPlaybackAvailable, this, [this]() {
        if (m_isPluginPlayback || m_isLoadingTrack.load() || audio_is_playing()) return;
        if (!m_playbackManager->selectActivePlugin(m_spotifySoloist->pluginId())) return;
        m_playingWave = false;
        m_playQueue.clear();
        m_playQueueIndex = -1;
        m_currentTrack = {};
        m_hasPendingPluginTrack = false;
        m_isPluginPlayback = true;
        syncSourceSwitcherButtons("Spotify");
        m_spotifySoloist->adoptExternalPlayback();
    });
    connect(m_spotifySoloist, &SpotifySoloistPlugin::transportAvailable, m_soloistSession,
            &SpotifySoloistSession::setTransportAvailable);
    connect(m_spotifySoloist, &SpotifySoloistPlugin::authorizationChanged, m_soloistSession,
            &SpotifySoloistSession::setAuthorized);
    m_playbackManager->initializeAll({});

    connect(m_playbackManager, &PlaybackManager::debugLog, this, &MainWindow::appendDebugLog);

    connect(m_playbackManager, &PlaybackManager::playbackStarted, this, [this](const PlaybackTrackInfo& track) {
        if (!m_isPluginPlayback) return;
        m_isLoadingTrack.store(false);
        m_hasStartedPlaying = true;
        m_isPaused = false;
        m_hasCurrentTrack = true;

        if (m_hasPendingPluginTrack) {
            m_currentTrack = m_pendingPluginTrack;
            m_hasPendingPluginTrack = false;
        }
        if (!track.trackId.isEmpty()) {
            m_currentTrack.trackId = track.trackId;
        }
        if (!track.title.isEmpty()) {
            m_currentTrack.title = track.title;
        }
        if (!track.artist.isEmpty()) {
            m_currentTrack.artist = track.artist;
        }
        if (!track.album.isEmpty()) {
            m_currentTrack.albumName = track.album;
        }
        if (!track.albumId.isEmpty()) m_currentTrack.albumId = track.albumId;
        if (track.durationMs > 0) {
            m_currentTrack.durationMs = track.durationMs;
        }
        if (!track.spotifyUri.isEmpty()) {
            m_currentTrack.url = track.spotifyUri;
            m_currentTrack.spotifyUri = track.spotifyUri;
        }
        if (!track.coverUrl.isEmpty() && track.coverUrl != m_currentTrack.coverUrl) {
            m_currentTrack.coverUrl = track.coverUrl;
            m_currentTrack.coverPath.clear();
        }
        m_currentTrack.service = "Spotify";

        applyConfirmedTrackToDeck(m_currentTrack);
        m_homePage->recordPlayback(m_currentTrack);
        setPlaybackStatusText(MainWindow::tr("Воспроизведение (Spotify)"));
        syncPlayPauseButtons(true);
        updateActiveTrackVisuals();

        TrackItemData confirmedCopy = m_currentTrack;
        std::thread([this, confirmedCopy]() {
            try {
                py::gil_scoped_acquire acquire;
                if (m_pyServiceManager) {
                    m_pyServiceManager.attr("update_discord_presence")(
                        confirmedCopy.title.toStdString(),
                        confirmedCopy.artist.toStdString(),
                        confirmedCopy.service.toStdString(),
                        false,
                        confirmedCopy.coverUrl.toStdString()
                    );
                }
            } catch (...) {}
        }).detach();
    });

    connect(m_playbackManager, &PlaybackManager::playbackTrackMismatch, this,
            [this](const PlaybackTrackInfo& actualTrack, const PlaybackTrackInfo& requestedTrack) {
        if (!m_isPluginPlayback) return;
        m_isLoadingTrack.store(false);
        m_hasStartedPlaying = true;
        m_isPaused = false;
        m_hasCurrentTrack = true;
        m_hasPendingPluginTrack = false;

        m_currentTrack.title = actualTrack.title;
        m_currentTrack.artist = actualTrack.artist;
        m_currentTrack.service = "Spotify";
        if (actualTrack.durationMs > 0) m_currentTrack.durationMs = actualTrack.durationMs;
        m_currentTrack.coverPath.clear();

        applyConfirmedTrackToDeck(m_currentTrack);
        m_nowPlayingServiceBadge->setText(QString("%1  •  Spotify Free").arg(m_currentTrack.artist));
        setPlaybackStatusText("Воспроизведение (Spotify Free)");
        syncPlayPauseButtons(true);
        updateActiveTrackVisuals();
        showStatusToast(QString("Spotify Free запустил «%1 — %2» вместо «%3»")
                            .arg(actualTrack.artist, actualTrack.title, requestedTrack.title));
    });

    connect(m_playbackManager, &PlaybackManager::playbackPaused, this, [this](uint64_t posMs) {
        if (!m_isPluginPlayback || !m_hasCurrentTrack) return;
        m_isPaused = true;
        setPlaybackStatusText(MainWindow::tr("Пауза"));
        syncPlayPauseButtons(false);
        updateActiveTrackVisuals();
        if (!m_isUserSeeking && m_elapsedTimeLabel) {
            m_elapsedTimeLabel->setText(formatTimeMmSs(posMs));
        }
    });

    connect(m_playbackManager, &PlaybackManager::playbackPositionChanged, this, [this](uint64_t posMs, uint64_t durMs) {
        if (!m_isPluginPlayback || !m_hasCurrentTrack) return;
        if (m_isUserSeeking) return;
        if (m_uiSeekIgnoreUntilMs > 0) {
            qint64 nowEpoch = QDateTime::currentMSecsSinceEpoch();
            int64_t diff = static_cast<int64_t>(posMs) - static_cast<int64_t>(m_uiSeekTargetMs);
            if (nowEpoch < m_uiSeekIgnoreUntilMs && std::abs(diff) > 2500) {
                return;
            }
            m_uiSeekIgnoreUntilMs = 0;
        }
        if (m_elapsedTimeLabel) m_elapsedTimeLabel->setText(formatTimeMmSs(posMs));
        uint64_t effectiveDur = (durMs > 0) ? durMs : m_currentTrack.durationMs;
        if (durMs > 0) m_currentTrack.durationMs = durMs;
        if (m_totalTimeLabel) m_totalTimeLabel->setText(formatTimeMmSs(effectiveDur));
        if (m_seekSlider && effectiveDur > 0) {
            int sliderPos = qBound(0, static_cast<int>((posMs * 1000ULL) / effectiveDur), 1000);
            m_seekSlider->setValue(sliderPos);
        }
    });

    connect(m_playbackManager, &PlaybackManager::externalTrackChanged, this, [this](const PlaybackTrackInfo& extTrack) {
        if (!m_isPluginPlayback || (!m_hasCurrentTrack && !m_hasPendingPluginTrack)) return;
        if (extTrack.title.isEmpty()) return;
        m_hasPendingPluginTrack = false;
        m_hasCurrentTrack = true;
        m_currentTrack = {};
        m_currentTrack.trackId = extTrack.trackId;
        m_currentTrack.url = extTrack.spotifyUri;
        m_currentTrack.spotifyUri = extTrack.spotifyUri;
        m_currentTrack.title = extTrack.title;
        if (!extTrack.artist.isEmpty()) m_currentTrack.artist = extTrack.artist;
        m_currentTrack.albumName = extTrack.album;
        m_currentTrack.albumId = extTrack.albumId;
        if (extTrack.durationMs > 0) m_currentTrack.durationMs = extTrack.durationMs;
        if (!extTrack.coverUrl.isEmpty() && extTrack.coverUrl != m_currentTrack.coverUrl) {
            m_currentTrack.coverUrl = extTrack.coverUrl;
            m_currentTrack.coverPath.clear();
        }
        m_currentTrack.service = "Spotify";

        for (int i = 0; i < m_playQueue.size(); ++i) {
            if (m_playQueue[i].matches(m_currentTrack)) {
                m_playQueueIndex = i;
                m_currentTrack.sources = m_playQueue[i].sources;
                if (!m_playQueue[i].coverPath.isEmpty()) {
                    m_currentTrack.coverPath = m_playQueue[i].coverPath;
                }
                if (m_currentTrack.coverUrl.isEmpty() && !m_playQueue[i].coverUrl.isEmpty()) {
                    m_currentTrack.coverUrl = m_playQueue[i].coverUrl;
                }
                m_currentTrack.likedSp = m_playQueue[i].likedSp;
                m_currentTrack.likedYm = m_playQueue[i].likedYm;
                break;
            }
        }

        applyConfirmedTrackToDeck(m_currentTrack);
        updateActiveTrackVisuals();
    });

    connect(m_playbackManager, &PlaybackManager::playbackStopped, this, [this]() {
        if (!m_isPluginPlayback || !m_hasStartedPlaying || m_isLoadingTrack.load()) return;
        m_hasStartedPlaying = false;
        onTrackFinishedAutoAdvance();
    });

    connect(m_playbackManager, &PlaybackManager::playbackFailed, this, [this](const QString& code, const QString& reason) {
        if (!m_isPluginPlayback || (!m_hasCurrentTrack && !m_hasPendingPluginTrack)) return;
        if (code.startsWith("SEEK_")) {
            m_uiSeekIgnoreUntilMs = 0;
            showStatusToast(reason);
            return;
        }
        appendDebugLog(QString("[PlaybackPlugin:%1] %2").arg(code, reason));
        if (code == "INVALID_SPOTIFY_URI") {
            m_isLoadingTrack.store(false);
            setPlaybackStatusText(MainWindow::tr("Нет Spotify URI"));
            syncPlayPauseButtons(false);
            showStatusToast(reason);
            updateActiveTrackVisuals();
            return;
        }
        m_isLoadingTrack.store(false);
        m_hasPendingPluginTrack = false;
        setPlaybackStatusText(MainWindow::tr("Ошибка Spotify Soloist"));
        showStatusToast(reason);
        updateActiveTrackVisuals();
    });

    connect(m_playbackManager, &PlaybackManager::pluginDisconnected, this, [this](const QString& reason) {
        if (!m_isPluginPlayback) return;
        m_isLoadingTrack.store(false);
        m_hasPendingPluginTrack = false;
        m_isPaused = true;
        setPlaybackStatusText(MainWindow::tr("Spotify отключён"));
        syncPlayPauseButtons(false);
        updateActiveTrackVisuals();
        showStatusToast(reason);
    });

    appendDebugLog("[System] Melodia запущена (Rust DSP и Spotify Soloist)");
    logWindowGeometryDiagnostics("InitComplete", m_settings.windowWidth, m_settings.windowHeight);

    QTimer::singleShot(1200, m_soloistSession, &SpotifySoloistSession::restore);
    pollPythonDebugLogs();

    QString initialTab = m_settings.startupTab;
    if (initialTab == "Last") {
        initialTab = m_settings.lastActiveTab.isEmpty() ? "Home" : m_settings.lastActiveTab;
    }
    if (initialTab == "Home") {
        onShowHome();
    } else if (initialTab == "Playlists") {
        onOpenPlaylistsTab();
    } else if (initialTab == "Yandex" || initialTab == "Local" || initialTab == "Spotify") {
        onSelectServiceTab(initialTab);
    } else {
        onShowHome();
    }

    m_visualTimer = new QTimer(this);
    connect(m_visualTimer, &QTimer::timeout, this, &MainWindow::onVisualAnimationTick);
    m_visualTimer->setInterval(16);

    m_spectrumTimer = new QTimer(this);
    connect(m_spectrumTimer, &QTimer::timeout, this, &MainWindow::onEngineStateTick);
    m_spectrumTimer->start(180);
    if (m_launchOnboarding) QTimer::singleShot(0, this, &MainWindow::startOnboarding);
}

void MainWindow::startOnboarding() {
    if (m_onboarding) return;
    auto* flow = new Onboarding(m_settings.userNickname, m_settings.userAvatarPath, nullptr);
    m_onboarding = flow;
    flow->setAttribute(Qt::WA_DeleteOnClose);
    connect(flow, &QDialog::finished, this, [this](int result) {
        m_onboarding = nullptr;
        if (result == QDialog::Accepted) {
            if (!qApp->property("previewOnboarding").toBool()) setupSystemTray();
            onShowHome();
            show();
        } else if (m_launchOnboarding && !isVisible()) {
            qApp->quit();
        }
    });
    connect(flow, &Onboarding::profileChanged, this, [this](const QString& name, const QString& avatar) {
        m_settings.userNickname = name;
        m_settings.userAvatarPath = avatar;
        updateTopProfileBadge();
        m_homePage->setNickname(name);
        saveSettingsToDisk();
    });
    connect(flow, &Onboarding::spotifyConnect, m_soloistSession, &SpotifySoloistSession::connectWithKey);
    connect(flow, &Onboarding::yandexConnect, this, &MainWindow::onYandexAuth);
    connect(flow, &Onboarding::githubRestore, this, &MainWindow::onGistDownloadRequested);
    connect(flow, &Onboarding::discordConfigure, this, [this](const QString& id) {
        onDiscordConfigUpdated(true, id);
    });
    connect(m_soloistSession, &SpotifySoloistSession::statusChanged, flow,
            [flow](const QString& status, bool, bool busy, bool authorized) {
        flow->spotifyStatus(status, busy, authorized);
    });
    m_soloistSession->publishStatus();
    flow->open();
    if (!m_settings.yandexToken.isEmpty()) onYandexAuth(m_settings.yandexToken);
}

MainWindow::~MainWindow() {
    qApp->removeEventFilter(this);
    delete m_onboarding;
    saveSettingsToDisk();
    m_playRequestId.fetch_add(1);
    m_viewRequestId.fetch_add(1);
    m_playlistRequestId.fetch_add(1);
    m_isLoadingTrack.store(false);
    audio_stop();

    try {
        py::gil_scoped_acquire acquire;
        m_pyServiceManager = py::object();
        m_pyMusicModule = py::module_();
    } catch (...) {}
}

void MainWindow::setupFramelessWindow() {
    setWindowTitle("Melodia (Мелодия) 1.0.0");
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowMinMaxButtonsHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowIcon(QApplication::windowIcon());
    setMinimumSize(960, 620);
}

void MainWindow::applyWin11DwmAttributes() {
#ifdef _WIN32
    HWND hwnd = reinterpret_cast<HWND>(winId());
    BOOL dark = (relativeLuminance(m_settings.bgColor) < 0.52) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    int cornerPref = 2;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    int backdropType = (m_settings.transparentWindowBg || m_settings.windowOpacity <= 5) ? 1 : 2;
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));
#endif
}

void MainWindow::loadBundledFonts() {
    QDir fontDir("assets/fonts");
    QStringList fontFiles = fontDir.entryList({"*.ttf", "*.otf"}, QDir::Files);
    for (const QString& file : fontFiles) {
        int id = QFontDatabase::addApplicationFont(fontDir.filePath(file));
        if (id != -1) {
            QStringList families = QFontDatabase::applicationFontFamilies(id);
            for (const QString& fam : families) {
                if (!m_loadedFontFamilies.contains(fam)) {
                    m_loadedFontFamilies.append(fam);
                }
            }
        }
    }
    if (m_loadedFontFamilies.isEmpty()) {
        m_loadedFontFamilies << "Mason Regular" << "Segoe UI Variable" << "Segoe UI" << "Consolas";
    }
}

void MainWindow::setupUi() {
    auto* central = new QWidget(this);
    central->setObjectName("centralRoot");

    auto* rootHLayout = new QHBoxLayout(central);
    rootHLayout->setContentsMargins(12, 12, 10, 12);
    rootHLayout->setSpacing(10);

    auto* workspaceWidget = new QWidget(central);
    auto* workspaceLayout = new QVBoxLayout(workspaceWidget);
    workspaceLayout->setContentsMargins(0, 0, 0, 0);
    workspaceLayout->setSpacing(10);

    m_topGlassBar = new QWidget(workspaceWidget);
    m_topGlassBar->setObjectName("topGlassPanel");
    auto* topBarLayout = new QGridLayout(m_topGlassBar);
    topBarLayout->setContentsMargins(12, 8, 12, 8);
    topBarLayout->setSpacing(8);
    m_headerNavigation = new QWidget(m_topGlassBar);
    m_headerSearch = new QWidget(m_topGlassBar);
    auto* navigationRow = new QHBoxLayout(m_headerNavigation);
    navigationRow->setContentsMargins(0, 0, 0, 0);
    navigationRow->setSpacing(4);
    auto* searchRow = new QHBoxLayout(m_headerSearch);
    searchRow->setContentsMargins(0, 0, 0, 0);
    searchRow->setSpacing(6);

    auto* brandLabel = new QPushButton("Melodia", m_topGlassBar);
    brandLabel->setCursor(Qt::PointingHandCursor);
    brandLabel->setToolTip(MainWindow::tr("Главная"));
    connect(brandLabel, &QPushButton::clicked, this, &MainWindow::onShowHome);
    brandLabel->setObjectName("brandHeaderLabel");

    m_tabYandexBtn = new QPushButton(MainWindow::tr("Яндекс"), m_topGlassBar);
    m_tabSpotifyBtn = new QPushButton("Spotify", m_topGlassBar);
    m_tabLocalBtn = new QPushButton(MainWindow::tr("Локальные"), m_topGlassBar);
    m_tabPlaylistsBtn = new QPushButton(QIcon("assets/icons/playlists.svg"), MainWindow::tr(" Плейлисты"), m_topGlassBar);
    m_tabPlaylistsBtn->setProperty("paletteIcon", "assets/icons/playlists.svg");

    for (auto* b : {m_tabYandexBtn, m_tabSpotifyBtn, m_tabLocalBtn, m_tabPlaylistsBtn}) {
        b->setCheckable(true);
        b->setObjectName("serviceTabBtn");
        b->setCursor(Qt::PointingHandCursor);
        b->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    }
    brandLabel->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    m_tabYandexBtn->setChecked(true);

    connect(m_tabYandexBtn, &QPushButton::clicked, this, [this]() { onSelectServiceTab("Yandex"); });
    connect(m_tabSpotifyBtn, &QPushButton::clicked, this, [this]() { onSelectServiceTab("Spotify"); });
    connect(m_tabLocalBtn, &QPushButton::clicked, this, [this]() { onSelectServiceTab("Local"); });
    connect(m_tabPlaylistsBtn, &QPushButton::clicked, this, &MainWindow::onOpenPlaylistsTab);

    m_mergeLibraryBtn = new QPushButton(MainWindow::tr("Объединить"), m_topGlassBar);
    m_mergeLibraryBtn->setIcon(QIcon("assets/icons/merge.svg"));
    m_mergeLibraryBtn->setProperty("paletteIcon", "assets/icons/merge.svg");
    m_mergeLibraryBtn->setCheckable(true);
    m_mergeLibraryBtn->setFocusPolicy(Qt::StrongFocus);
    m_mergeLibraryBtn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    m_mergeLibraryBtn->setObjectName("mergeLibraryToggleBtn");
    m_mergeLibraryBtn->setCursor(Qt::PointingHandCursor);
    m_mergeLibraryBtn->setToolTip(MainWindow::tr("Объединить медиатеку Яндекс Музыки, Spotify и локальных папок"));
    connect(m_mergeLibraryBtn, &QPushButton::toggled, this, &MainWindow::onToggleMergeLibrary);

    m_searchEdit = new QLineEdit(m_topGlassBar);
    m_searchEdit->setObjectName("minimalSearchInput");
    m_searchEdit->setMinimumWidth(120);
    auto* searchIcon = m_searchEdit->addAction(QIcon("assets/icons/search.svg"), QLineEdit::LeadingPosition);
    searchIcon->setProperty("paletteIcon", "assets/icons/search.svg");
    m_searchEdit->setPlaceholderText(MainWindow::tr("Поиск треков, альбомов, исполнителей..."));
    m_searchEdit->setClearButtonEnabled(true);

    m_searchScopeCombo = new MelodiaComboBox(m_topGlassBar);
    m_searchScopeCombo->addItem(MainWindow::tr("Все источники"), "All");
    m_searchScopeCombo->addItem(MainWindow::tr("Яндекс"), "Yandex");
    m_searchScopeCombo->addItem("Spotify", "Spotify");
    m_searchScopeCombo->addItem(MainWindow::tr("Локальные"), "Local");
    m_searchScopeCombo->setMinimumWidth(120);

    m_globalSearchBtn = new QPushButton(MainWindow::tr("Найти"), m_topGlassBar);
    m_globalSearchBtn->setObjectName("searchSubmitButton");
    m_globalSearchBtn->setCursor(Qt::PointingHandCursor);

    m_searchDebounceTimer = new QTimer(this);
    m_searchDebounceTimer->setSingleShot(true);
    m_searchDebounceTimer->setInterval(550);

    connect(m_searchEdit, &QLineEdit::textEdited, this, &MainWindow::onSearchTextEdited);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &MainWindow::onTriggerGlobalSearch);
    connect(m_searchScopeCombo, &QComboBox::activated, this, [this](int) {
        if (!m_searchEdit->text().trimmed().isEmpty()) onTriggerGlobalSearch();
    });
    connect(m_globalSearchBtn, &QPushButton::clicked, this, &MainWindow::onTriggerGlobalSearch);
    connect(m_searchDebounceTimer, &QTimer::timeout, this, &MainWindow::onTriggerGlobalSearch);

    m_topNicknameBtn = new QPushButton(m_settings.userNickname, m_topGlassBar);
    m_topNicknameBtn->setObjectName("profileHeaderButton");
    m_topNicknameBtn->setIconSize(QSize(26, 26));
    m_topNicknameBtn->setMinimumHeight(36);
    m_topNicknameBtn->setMaximumWidth(160);
    m_topNicknameBtn->setCursor(Qt::PointingHandCursor);
    m_topNicknameBtn->setToolTip(MainWindow::tr("Открыть профиль слушателя и Discord Rich Presence"));
    connect(m_topNicknameBtn, &QPushButton::clicked, this, [this]() { onOpenSettingsModal(3); });

    navigationRow->addWidget(brandLabel);
    navigationRow->addSpacing(4);
    navigationRow->addWidget(m_tabYandexBtn);
    navigationRow->addWidget(m_tabSpotifyBtn);
    navigationRow->addWidget(m_tabLocalBtn);
    navigationRow->addWidget(m_tabPlaylistsBtn);
    navigationRow->addWidget(m_mergeLibraryBtn);
    m_navigationHighlight = new NavigationHighlight(m_headerNavigation);
    m_navigationHighlight->hide();
    m_navigationHighlight->lower();
    searchRow->addWidget(m_searchEdit, 1);
    searchRow->addWidget(m_searchScopeCombo);
    searchRow->addWidget(m_globalSearchBtn);
    topBarLayout->addWidget(m_headerNavigation, 0, 0, Qt::AlignLeft);
    topBarLayout->addWidget(m_headerSearch, 0, 1);
    topBarLayout->addWidget(m_topNicknameBtn, 0, 2, Qt::AlignRight);
    topBarLayout->setColumnStretch(1, 1);

    // Рабочая область в QSplitter
    m_mainSplitter = new QSplitter(Qt::Horizontal, workspaceWidget);
    m_mainSplitter->setObjectName("workspaceSplitter");
    m_mainSplitter->setChildrenCollapsible(false);
    m_mainSplitter->setHandleWidth(8);

    m_leftGlassPane = new QWidget(m_mainSplitter);
    m_leftGlassPane->setObjectName("sideGlassPanel");
    m_leftGlassPane->setMinimumWidth(165);
    m_leftGlassPane->setMaximumWidth(420);
    auto* leftLayout = new QVBoxLayout(m_leftGlassPane);
    leftLayout->setContentsMargins(10, 10, 10, 10);
    leftLayout->setSpacing(8);

    auto* plHeaderRow = new QHBoxLayout();
    plHeaderRow->setSpacing(4);
    auto* plTitle = new QLabel(MainWindow::tr("Плейлисты"), m_leftGlassPane);
    plTitle->setObjectName("sectionSubHeader");
    plTitle->setMinimumWidth(85);

    auto* btnNewPl = new QPushButton(QIcon("assets/icons/plus.svg"), "", m_leftGlassPane);
    btnNewPl->setProperty("paletteIcon", "assets/icons/plus.svg");
    btnNewPl->setObjectName("iconOnlyBtn");
    btnNewPl->setIconSize(QSize(15, 15));
    btnNewPl->setFixedSize(30, 30);
    btnNewPl->setToolTip(tr("Создать новый плейлист"));
    btnNewPl->setCursor(Qt::PointingHandCursor);
    connect(btnNewPl, &QPushButton::clicked, this, [this]() {
        auto dummy = m_currentTrack;
        if (!m_hasCurrentTrack) {
            dummy.trackId = "init_track";
            dummy.title = "Избранный трек";
            dummy.artist = "Melodia";
            dummy.service = m_activeService == "Spotify" ? "Spotify" : "Yandex";
        }
        onAddToPlaylistMenu(dummy, QCursor::pos());
    });

    auto* addFolderBtn = new QPushButton(QIcon("assets/icons/folder.svg"), "", m_leftGlassPane);
    addFolderBtn->setProperty("paletteIcon", "assets/icons/folder.svg");
    addFolderBtn->setObjectName("iconOnlyBtn");
    addFolderBtn->setIconSize(QSize(15, 15));
    addFolderBtn->setFixedSize(30, 30);
    addFolderBtn->setToolTip(tr("Добавить локальную папку с аудиофайлами"));
    addFolderBtn->setCursor(Qt::PointingHandCursor);
    connect(addFolderBtn, &QPushButton::clicked, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(this, tr("Выберите папку с аудиофайлами"));
        if (!dir.isEmpty()) {
            showStatusToast(tr("Сканирование локальной папки..."));
            std::thread([this, dir]() {
                try {
                    py::gil_scoped_acquire acquire;
                    if (m_pyServiceManager) {
                        m_pyServiceManager.attr("scan_local_directory")(dir.toStdString());
                    }
                } catch (const std::exception& e) {
                    qWarning("Ошибка сканирования папки: %s", e.what());
                }
                QMetaObject::invokeMethod(this, [this]() {
                    onSelectServiceTab("Local");
                }, Qt::QueuedConnection);
            }).detach();
        }
    });

    plHeaderRow->addWidget(plTitle);
    plHeaderRow->addStretch();
    plHeaderRow->addWidget(btnNewPl);
    plHeaderRow->addWidget(addFolderBtn);

    m_playlistWidget = new QListWidget(m_leftGlassPane);
    m_playlistWidget->setObjectName("playlistSidebarWidget");
    m_playlistWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(m_playlistWidget, &QListWidget::itemClicked, this, &MainWindow::onPlaylistClicked);

    leftLayout->addLayout(plHeaderRow);
    leftLayout->addWidget(m_playlistWidget, 1);

    m_rightGlassPane = new QWidget(m_mainSplitter);
    m_rightGlassPane->setObjectName("mainGlassPanel");
    auto* rightLayout = new QVBoxLayout(m_rightGlassPane);
    rightLayout->setContentsMargins(16, 12, 16, 12);
    rightLayout->setSpacing(8);

    auto* headerRow = new QHBoxLayout();
    headerRow->setSpacing(8);

    m_trackListHeaderLabel = new QLabel(MainWindow::tr("Моя музыка"), m_rightGlassPane);
    m_trackListHeaderLabel->setTextFormat(Qt::PlainText);
    m_trackListHeaderLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_trackListHeaderLabel->setWordWrap(true);
    m_trackListHeaderLabel->setObjectName("mainSectionTitle");

    m_playlistHeaderActions = new QWidget(m_rightGlassPane);
    auto* plActLayout = new QHBoxLayout(m_playlistHeaderActions);
    plActLayout->setContentsMargins(0, 0, 0, 0);
    plActLayout->setSpacing(6);

    auto* btnAddAllTracks = new QPushButton(tr("＋ Куда добавить плейлист..."), m_playlistHeaderActions);
    btnAddAllTracks->setCursor(Qt::PointingHandCursor);
    connect(btnAddAllTracks, &QPushButton::clicked, this, [this, btnAddAllTracks]() {
        if (!m_allLoadedTracks.isEmpty()) {
            onAddEntirePlaylistMenu(
                m_allLoadedTracks,
                m_currentHeaderPlaylistTitle,
                btnAddAllTracks->mapToGlobal(QPoint(0, btnAddAllTracks->height()))
            );
        }
    });

    auto* btnDownloadAllTracks = new QPushButton(QIcon("assets/icons/download.svg"), MainWindow::tr(" Скачать плейлист"), m_playlistHeaderActions);
    btnDownloadAllTracks->setObjectName("accentPrimaryBtn");
    btnDownloadAllTracks->setCursor(Qt::PointingHandCursor);
    connect(btnDownloadAllTracks, &QPushButton::clicked, this, [this]() {
        if (!m_allLoadedTracks.isEmpty()) {
            onDownloadEntirePlaylistRequested(m_allLoadedTracks, m_currentHeaderPlaylistTitle);
        }
    });

    plActLayout->addWidget(btnAddAllTracks);
    plActLayout->addWidget(btnDownloadAllTracks);
    m_playlistHeaderActions->hide();

    headerRow->addWidget(m_trackListHeaderLabel, 1);
    headerRow->addWidget(m_playlistHeaderActions);

    m_centerStack = new QStackedWidget(m_rightGlassPane);
    m_centerStack->setMinimumSize(380, 300);

    auto* trackPage = new QWidget(m_centerStack);
    auto* trackPageLayout = new QVBoxLayout(trackPage);
    trackPageLayout->setContentsMargins(0, 0, 0, 0);
    trackPageLayout->setSpacing(0);

    m_catalogBar = new QWidget(trackPage);
    auto* catalogBarLayout = new QHBoxLayout(m_catalogBar);
    catalogBarLayout->setContentsMargins(0, 0, 0, 6);
    catalogBarLayout->setSpacing(4);
    m_catalogBack = new QPushButton(MainWindow::tr("Назад"), m_catalogBar);
    catalogBarLayout->addWidget(m_catalogBack);
    connect(m_catalogBack, &QPushButton::clicked, this, [this] {
        if (m_catalogHistory.size() > 1) {
            m_catalogHistory.removeLast();
            openCatalogEntity(m_catalogHistory.last());
        } else {
            if (m_activeService == "Home" && m_searchEdit->text().trimmed().isEmpty()) onShowHome();
            else onTriggerGlobalSearch();
        }
    });
    auto* categoryGroup = new QButtonGroup(m_catalogBar);
    m_catalogCategories = categoryGroup;
    for (const auto& category : QList<QPair<QString, QString>>{
             {"track", MainWindow::tr("Треки")}, {"artist", MainWindow::tr("Исполнители")}, {"album", MainWindow::tr("Альбомы")}, {"playlist", MainWindow::tr("Плейлисты")}}) {
        auto* button = new QPushButton(category.second, m_catalogBar);
        button->setCheckable(true);
        button->setChecked(category.first == m_catalogKind);
        categoryGroup->addButton(button);
        catalogBarLayout->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, category] {
            m_catalogKind = category.first;
            onTriggerGlobalSearch();
        });
    }
    catalogBarLayout->addStretch();
    trackPageLayout->addWidget(m_catalogBar);
    m_catalogBar->hide();

    m_catalogProfile = new QWidget(trackPage);
    m_catalogProfile->setObjectName("catalogProfile");
    m_catalogProfile->setAttribute(Qt::WA_StyledBackground);
    auto* profileLayout = new QHBoxLayout(m_catalogProfile);
    profileLayout->setContentsMargins(10, 8, 12, 8);
    profileLayout->setSpacing(12);
    m_catalogAvatar = new QLabel(QStringLiteral("♪"), m_catalogProfile);
    m_catalogAvatar->setFixedSize(52, 52);
    m_catalogAvatar->setAlignment(Qt::AlignCenter);
    m_catalogName = new QLabel(m_catalogProfile);
    m_catalogName->setObjectName("trackRowTitle");
    m_catalogName->setTextFormat(Qt::PlainText);
    m_catalogName->setWordWrap(true);
    m_artistTrackToggle = new QPushButton(MainWindow::tr("Все треки"), m_catalogProfile);
    connect(m_artistTrackToggle, &QPushButton::clicked, this, [this] {
        const auto row = m_trackListWidget->currentRow();
        m_artistPreview = !m_artistPreview;
        m_artistTrackToggle->setText(m_artistPreview ? MainWindow::tr("Все треки") : MainWindow::tr("Популярные треки"));
        applyCatalogTrackLayout();
        for (int i = 0; i < m_trackListWidget->count(); ++i) {
            auto* item = m_trackListWidget->item(i);
            item->setHidden(m_artistPreview && i >= 6);
            item->setSizeHint(QSize(m_artistPreview ? m_trackListWidget->gridSize().width() : 0, 56));
        }
        appendNextTrackPage();
        if (row >= 0 && row < m_trackListWidget->count()) m_trackListWidget->setCurrentRow(row);
        m_catalogSpace->setVisible(m_artistPreview && !m_artistAlbumsExpanded);
    });
    profileLayout->addWidget(m_catalogAvatar);
    auto* profileText = new QVBoxLayout;
    profileText->setSpacing(2);
    profileText->addWidget(m_catalogName);
    m_catalogBio = new QPushButton(m_catalogProfile);
    m_catalogBio->setFlat(true);
    m_catalogBio->setCursor(Qt::PointingHandCursor);
    m_catalogBio->hide();
    connect(m_catalogBio, &QPushButton::clicked, this, [this] {
        ModalPanel dialog(this);
        dialog.setWindowTitle(m_catalogName->text());
        auto* layout = new QVBoxLayout(&dialog);
        auto* text = new QTextBrowser(&dialog);
        text->setPlainText(m_catalogBio->property("description").toString());
        layout->addWidget(text);
        auto* close = new QPushButton(MainWindow::tr("Закрыть"), &dialog);
        connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
        layout->addWidget(close, 0, Qt::AlignRight);
        dialog.resize(qMin(width() - 30, 580), 320);
        dialog.exec();
    });
    profileText->addWidget(m_catalogBio, 0, Qt::AlignLeft);
    profileLayout->addLayout(profileText, 1);
    profileLayout->addWidget(m_artistTrackToggle);
    trackPageLayout->addWidget(m_catalogProfile);
    m_catalogProfile->hide();

    m_catalogMessage = new QLabel(trackPage);
    m_catalogMessage->setWordWrap(true);
    m_catalogMessage->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    m_catalogMessage->setTextFormat(Qt::PlainText);
    trackPageLayout->addWidget(m_catalogMessage);
    m_catalogMessage->hide();

    m_artistAlbumToggle = new QPushButton(MainWindow::tr("Все релизы"), trackPage);
    connect(m_artistAlbumToggle, &QPushButton::clicked, this, [this] {
        m_artistAlbumsExpanded = !m_artistAlbumsExpanded;
        m_artistAlbumToggle->setText(m_artistAlbumsExpanded ? MainWindow::tr("Свернуть релизы")
                                                            : MainWindow::tr("Все релизы"));
        const int from = m_catalogItems->height();
        showCatalogItems(m_artistAlbums, !m_artistAlbumsExpanded);
        m_catalogSpace->setVisible(m_artistPreview && !m_artistAlbumsExpanded);
        if (!m_reduceMotion) {
            m_catalogItems->parentWidget()->layout()->activate();
            const int to = m_catalogItems->height();
            const int maximum = m_catalogItems->maximumHeight();
            m_catalogItems->setMinimumHeight(qMin(from, to));
            UiMotion::animate(m_catalogItems, "releaseListHeight", from, to, 175,
                [this](const QVariant& value) { m_catalogItems->setMaximumHeight(value.toInt()); },
                [this, maximum] {
                    m_catalogItems->setMinimumHeight(m_artistAlbumsExpanded ? 0 : 146);
                    m_catalogItems->setMaximumHeight(maximum);
                });
        }
    });
    m_artistAlbumToggle->hide();

    m_catalogItems = new QListWidget(trackPage);
    m_catalogItems->setObjectName("catalogItems");
    m_catalogItems->setAccessibleName(MainWindow::tr("Альбомы, исполнители и плейлисты"));
    m_catalogItems->setUniformItemSizes(true);
    m_catalogItems->setIconSize(QSize(36, 36));
    const auto openItem = [this](QListWidgetItem* item) {
        if (item) openCatalogEntity(item->data(Qt::UserRole).toMap());
    };
    connect(m_catalogItems, &QListWidget::itemClicked, this, openItem);
    connect(m_catalogItems, &QListWidget::itemActivated, this, openItem);
    m_catalogItems->hide();

    m_trackListWidget = new QListWidget(trackPage);
    m_trackListWidget->setObjectName("mainTrackListWidget");
    m_trackListWidget->setContextMenuPolicy(Qt::CustomContextMenu);
    m_trackListWidget->setSelectionMode(QAbstractItemView::SingleSelection);
    m_trackListWidget->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_trackListWidget->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);


    connect(m_trackListWidget, &QListWidget::itemClicked, this, &MainWindow::onTrackItemClicked);
    connect(m_trackListWidget, &QListWidget::itemActivated, this, &MainWindow::onTrackItemClicked);
    connect(m_trackListWidget, &QWidget::customContextMenuRequested, this, &MainWindow::onTrackListContextMenu);
    connect(m_trackListWidget->verticalScrollBar(), &QScrollBar::valueChanged, this, &MainWindow::onTrackListScrolled);

    m_emptyStateWidget = new QWidget(trackPage);
    auto* emptyLayout = new QVBoxLayout(m_emptyStateWidget);
    emptyLayout->setAlignment(Qt::AlignCenter);
    emptyLayout->setSpacing(10);

    auto* emptyTitle = new QLabel(MainWindow::tr("Медиатека пока пуста"), m_emptyStateWidget);
    emptyTitle->setObjectName("mainSectionTitle");
    emptyTitle->setAlignment(Qt::AlignCenter);

    auto* emptyDesc = new QLabel(
        tr("Подключите аккаунт Яндекс Музыки или Spotify в настройках,\n"
           "воспользуйтесь поиском сверху или добавьте локальную папку с музыкой."),
        m_emptyStateWidget
    );
    emptyDesc->setObjectName("nowPlayingSubLabel");
    emptyDesc->setAlignment(Qt::AlignCenter);

    auto* emptyConnectBtn = new QPushButton(tr("Подключить Яндекс Музыку / Spotify"), m_emptyStateWidget);
    emptyConnectBtn->setObjectName("accentPrimaryBtn");
    emptyConnectBtn->setCursor(Qt::PointingHandCursor);
    connect(emptyConnectBtn, &QPushButton::clicked, this, [this]() { onOpenSettingsModal(2); });

    emptyLayout->addWidget(emptyTitle);
    emptyLayout->addWidget(emptyDesc);
    emptyLayout->addSpacing(4);
    emptyLayout->addWidget(emptyConnectBtn, 0, Qt::AlignCenter);
    m_emptyStateWidget->hide();

    m_trackListWidget->setMaximumWidth(1460);
    m_trackListLane = new QWidget(trackPage);
    auto* trackListLane = new QHBoxLayout(m_trackListLane);
    trackListLane->setContentsMargins(0, 0, 0, 0);
    trackListLane->addStretch();
    auto* libraryColumn = new QWidget(m_trackListLane);
    libraryColumn->setMaximumWidth(1460);
    auto* libraryLayout = new QVBoxLayout(libraryColumn);
    libraryLayout->setContentsMargins(0, 0, 0, 0);
    libraryLayout->setSpacing(2);
    m_libraryHeading = new QWidget(libraryColumn);
    auto* headings = new QHBoxLayout(m_libraryHeading);
    headings->setContentsMargins(10, 4, 10, 4);
    headings->setSpacing(12);
    headings->addSpacing(44);
    const auto heading = [&](const QString& name, int width, int stretch = 0) {
        auto* label = new QLabel(name, m_libraryHeading);
        label->setObjectName("sectionSubHeader");
        if (width) label->setFixedWidth(width);
        headings->addWidget(label, stretch);
        return label;
    };
    heading(tr("Композиция"), 0, 5);
    m_albumHeading = heading(tr("Альбом"), 0, 3);
    heading(tr("Источник"), 66);
    heading(tr("Время"), 42);
    headings->addSpacing(118);
    libraryLayout->addWidget(m_libraryHeading);
    libraryLayout->addWidget(m_trackListWidget, 1);
    m_trackListWidget->viewport()->installEventFilter(this);
    trackListLane->addWidget(libraryColumn, 200);
    trackListLane->addStretch();
    trackPageLayout->addWidget(m_trackListLane, 1);
    trackPageLayout->addWidget(m_artistAlbumToggle, 0, Qt::AlignLeft);
    trackPageLayout->addWidget(m_catalogItems, 1);
    trackPageLayout->addWidget(m_emptyStateWidget, 1);
    m_catalogSpace = new QWidget(trackPage);
    trackPageLayout->addWidget(m_catalogSpace, 1);
    m_catalogSpace->hide();

    m_playlistsView = new PlaylistsViewWidget(m_centerStack);
    connect(m_playlistsView, &PlaylistsViewWidget::searchPlaylistsRequested, this, &MainWindow::onSearchSpotifyPlaylists);
    connect(m_playlistsView, &PlaylistsViewWidget::spotifySyncRequested, this, &MainWindow::onSpotifySyncRequested);
    connect(m_playlistsView, &PlaylistsViewWidget::spotifyImportRequested, this, [this]() {
        bool accepted = false;
        const auto urlOrUri = ModalPanel::getText(this, tr("Импорт Spotify"), tr("Ссылка на трек, альбом или плейлист"),
                                                   QLineEdit::Normal, {}, &accepted).trimmed();
        if (!accepted || urlOrUri.isEmpty()) return;
        showStatusToast(tr("Импорт ссылки Spotify..."));
        std::thread([this, urlOrUri]() {
            bool ok = false;
            QString msg = "Не удалось импортировать ссылку Spotify";
            try {
                py::gil_scoped_acquire acquire;
                if (m_pyServiceManager && py::hasattr(m_pyServiceManager, "import_spotify_url")) {
                    py::dict res = m_pyServiceManager.attr("import_spotify_url")(urlOrUri.toStdString());
                    ok = res.contains("ok") ? res["ok"].cast<bool>() : false;
                    if (res.contains("message")) {
                        msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
                    }
                }
            } catch (...) {}
            QMetaObject::invokeMethod(this, [this, ok, msg]() {
                showStatusToast(msg);
                if (ok) {
                    m_tabTrackCache.clear();
                    refreshSidebarPlaylistsAsync();
                }
            }, Qt::QueuedConnection);
        }).detach();
    });

    connect(m_playlistsView, &PlaylistsViewWidget::reloadAllPlaylistsRequested, this, &MainWindow::onReloadAllLibraryPlaylists);
    connect(m_playlistsView, &PlaylistsViewWidget::openPlaylistTracksRequested, this, &MainWindow::onOpenCustomPlaylistTracks);
    connect(m_playlistsView, &PlaylistsViewWidget::downloadEntirePlaylistRequested, this, [this](const PlaylistCardData& pl) {
        showStatusToast(tr("Подготовка скачивания плейлиста «%1»...").arg(pl.title));
        std::thread([this, pl]() {
            QList<TrackItemData> trs;
            try {
                py::gil_scoped_acquire acquire;
                if (!m_pyServiceManager) return;
                py::dict meta;
                meta["id"] = pl.id.toStdString();
                meta["remote_id"] = pl.remoteId.toStdString();
                meta["title"] = pl.title.toStdString();
                meta["service"] = pl.service.toStdString();
                py::list res = m_pyServiceManager.attr("open_custom_playlist_tracks")(meta);
                trs = parsePyTrackList(res);
            } catch (...) {}
            QMetaObject::invokeMethod(this, [this, trs, pl]() {
                if (!trs.isEmpty()) {
                    onDownloadEntirePlaylistRequested(trs, pl.title);
                } else {
                    showStatusToast(tr("Не удалось получить треки плейлиста для скачивания"));
                }
            }, Qt::QueuedConnection);
        }).detach();
    });

    m_settingsView = new SettingsDialog(&m_settings, m_loadedFontFamilies, m_centerStack, 0);
    connect(m_settingsView, &SettingsDialog::appearanceChanged, this, &MainWindow::applyVisualCustomization);
    connect(m_settingsView, &SettingsDialog::windowOpacityChanged, this, &MainWindow::onWindowOpacityChanged);
    connect(m_settingsView, &SettingsDialog::windowOpacitySaved, this, &MainWindow::saveSettingsToDisk);
    connect(m_settingsView, &SettingsDialog::windowResolutionChanged, this, &MainWindow::onWindowResolutionChanged);
    connect(m_settingsView, &SettingsDialog::reloadPluginsRequested, this, &MainWindow::onReloadPluginsRequested);
    connect(m_settingsView, &SettingsDialog::pluginToggled, this, &MainWindow::onPluginToggled);
    connect(m_settingsView, &SettingsDialog::gistUploadRequested, this, &MainWindow::onGistUploadRequested);
    connect(m_settingsView, &SettingsDialog::gistDownloadRequested, this, &MainWindow::onGistDownloadRequested);
    connect(m_settingsView, &SettingsDialog::eqChanged, this, &MainWindow::onEqUpdated);
    connect(m_settingsView, &SettingsDialog::eq10BandChanged, this, &MainWindow::onEq10BandUpdated);
    connect(m_settingsView, &SettingsDialog::userProfileChanged, this, [this]() {
        updateTopProfileBadge();
        if (m_homePage) m_homePage->setNickname(m_settings.userNickname);
        saveSettingsToDisk();
        showStatusToast(tr("Профиль «%1» обновлён").arg(m_settings.userNickname));
    });
    connect(m_settingsView, &SettingsDialog::yandexAuthRequested, this, [this](const QString& token) {
        onYandexAuth(token);
        m_settingsView->setAuthStatusText(MainWindow::tr("Подключение к Яндекс Музыке…"));
    });
    connect(m_settingsView, &SettingsDialog::yandexBrowserLoginRequested, this, &MainWindow::onYandexBrowserLogin);
    connect(m_settingsView, &SettingsDialog::yandexSyncRequested, this, &MainWindow::onYandexSyncRequested);
    connect(m_settingsView, &SettingsDialog::spotifySyncRequested, this, &MainWindow::onSpotifySyncRequested);
    connect(m_settingsView, &SettingsDialog::githubCheckRequested, this, &MainWindow::onGithubCheckRequested);
    connect(m_settingsView, &SettingsDialog::soloistConnectRequested, m_soloistSession,
            &SpotifySoloistSession::connectWithKey);
    connect(m_settingsView, &SettingsDialog::soloistRemoveRequested, m_soloistSession,
            &SpotifySoloistSession::removeKey);
    connect(m_soloistSession, &SpotifySoloistSession::statusChanged, m_settingsView,
            &SettingsDialog::setSoloistStatus);
    connect(m_soloistSession, &SpotifySoloistSession::executableRequired, this, [this](const QString& key) {
        QWidget* owner = m_onboarding ? static_cast<QWidget*>(m_onboarding) : this;
        if (!ModalPanel::confirm(owner, tr("Spotify Soloist"),
            tr("Загрузить и установить Spotify Soloist с официального сервера Spotify для текущего пользователя?"))) return;
        m_soloistSession->installLatest(key, [](const QByteArray& archive, const QString& file) {
            try {
                py::gil_scoped_acquire acquire;
                py::module_::import("soloist_install").attr("extract_executable")(
                    py::bytes(archive.constData(), archive.size()), file.toStdString(),
#ifdef Q_OS_WIN
                    true
#else
                    false
#endif
                );
                return true;
            } catch (const std::exception&) {
                return false;
            }
        });
    });
    m_soloistSession->publishStatus();
    connect(m_settingsView, &SettingsDialog::discordConfigChanged, this, [this](bool enabled, const QString& clientId) {
        onDiscordConfigUpdated(enabled, clientId);
        if (m_settingsView) {
            m_settingsView->setAuthStatusText(
                enabled
                    ? QString("Discord Rich Presence перезапущен (ID: %1)").arg(clientId)
                    : "Discord Rich Presence отключен"
            );
        }
    });
    connect(m_settingsView, &SettingsDialog::openLibraryTransferRequested, this, &MainWindow::onOpenLibraryTransferDialog);
    connect(m_settingsView, &SettingsDialog::closeSettingsRequested, this, &MainWindow::onCloseEmbeddedSettings);

    m_centerStack->addWidget(trackPage);      // index 0
    m_centerStack->addWidget(m_playlistsView); // index 1
    m_centerStack->addWidget(m_settingsView);  // index 2
    m_homePage = new HomePage(m_centerStack);
    m_homePage->setNickname(m_settings.userNickname);
    m_centerStack->addWidget(m_homePage);
    connect(m_centerStack, &QStackedWidget::currentChanged, this, &MainWindow::animatePageTransition);
    if (auto* tabs = m_settingsView->findChild<QTabWidget*>("settingsTabs")) {
        connect(tabs, &QTabWidget::currentChanged, this, [this] {
            if (m_centerStack->currentWidget() == m_settingsView) animatePageTransition();
        });
    }
    connect(m_homePage, &HomePage::openService, this, &MainWindow::onSelectServiceTab);
    connect(m_homePage, &HomePage::openAlbum, this, &MainWindow::openCatalogEntity);
    connect(m_homePage, &HomePage::playRecent, this, [this](const QList<TrackItemData>& tracks, int index) {
        m_playingWave = false;
        m_playQueue = tracks;
        m_prefetchedQueueIndex = -1;
        playTrackFromQueue(index);
    });

    rightLayout->addLayout(headerRow);
    rightLayout->addWidget(m_centerStack, 1);

    m_mainSplitter->addWidget(m_leftGlassPane);
    m_mainSplitter->addWidget(m_rightGlassPane);
    m_mainSplitter->setStretchFactor(0, 0);
    m_mainSplitter->setStretchFactor(1, 1);
    m_mainSplitter->setSizes({195, 980});

    // Панель быстрого запуска «Моей волны» над нижней панелью
    auto* waveQuickBar = new QWidget(workspaceWidget);
    waveQuickBar->setObjectName("waveQuickPanel");
    waveQuickBar->setMinimumHeight(36);
    auto* waveBarLayout = new QHBoxLayout(waveQuickBar);
    waveBarLayout->setContentsMargins(14, 4, 14, 4);
    waveBarLayout->setSpacing(8);

    auto* showWave = new QPushButton(MainWindow::tr("Моя волна"), waveQuickBar);
    auto* newWave = new QPushButton(QIcon("assets/icons/wave.svg"), MainWindow::tr("Новая волна"), waveQuickBar);
    newWave->setProperty("paletteIcon", "assets/icons/wave.svg");
    showWave->setObjectName("showCurrentWave");
    newWave->setObjectName("startNewWave");
    for (auto* button : {showWave, newWave}) {
        button->setProperty("waveAction", true);
        button->setCursor(Qt::PointingHandCursor);
    }
    connect(showWave, &QPushButton::clicked, this, &MainWindow::onShowWave);
    auto* waveSources = new QMenu(newWave);
    for (const auto& source : {QStringLiteral("All"), QStringLiteral("Yandex"), QStringLiteral("Spotify")}) {
        const auto label = source == "All" ? MainWindow::tr("Все источники")
            : source == "Yandex" ? MainWindow::tr("Яндекс Музыка") : source;
        waveSources->addAction(label, this, [this, source] { onTriggerWaveStream(source); });
    }
    newWave->setMenu(waveSources);

    m_playbackStatusLabel = new QLabel(MainWindow::tr("Ожидание"), waveQuickBar);
    m_playbackStatusLabel->setObjectName("playbackStatusPill");

    auto* srcCaption = new QLabel(tr("Источник очереди"), waveQuickBar);
    srcCaption->setObjectName("sectionSubHeader");

    m_srcSwitchSpotifyBtn = new QPushButton("Spotify", waveQuickBar);
    m_srcSwitchSpotifyBtn->setObjectName("wavePillBtn");
    m_srcSwitchSpotifyBtn->setCheckable(true);
    m_srcSwitchSpotifyBtn->setCursor(Qt::PointingHandCursor);
    m_srcSwitchSpotifyBtn->setToolTip(tr("Переключить источник текущей очереди на Spotify"));

    m_srcSwitchYandexBtn = new QPushButton(MainWindow::tr("Яндекс"), waveQuickBar);
    m_srcSwitchYandexBtn->setObjectName("wavePillBtn");
    m_srcSwitchYandexBtn->setCheckable(true);
    m_srcSwitchYandexBtn->setCursor(Qt::PointingHandCursor);
    m_srcSwitchYandexBtn->setToolTip(tr("Переключить воспроизведение текущей очереди на Яндекс Музыку (Rust DSP)"));

    connect(m_srcSwitchSpotifyBtn, &QPushButton::clicked, this, [this]() { onSwitchPlaybackSource("Spotify"); });
    connect(m_srcSwitchYandexBtn, &QPushButton::clicked, this, [this]() { onSwitchPlaybackSource("Yandex"); });

    waveBarLayout->addWidget(showWave);
    waveBarLayout->addWidget(newWave);
    waveBarLayout->addSpacing(12);
    waveBarLayout->addWidget(srcCaption);
    waveBarLayout->addWidget(m_srcSwitchSpotifyBtn);
    waveBarLayout->addWidget(m_srcSwitchYandexBtn);
    waveBarLayout->addStretch();
    waveBarLayout->addWidget(m_playbackStatusLabel);

    // Нижняя панель плеера (78px) с компактными минималистичными кнопками
    auto* bottomDeck = new QWidget(workspaceWidget);
    bottomDeck->setObjectName("playerBottomDeck");
    bottomDeck->setMinimumHeight(88);
    auto* deckLayout = new QHBoxLayout(bottomDeck);
    deckLayout->setContentsMargins(14, 8, 14, 8);
    deckLayout->setSpacing(12);

    m_nowPlayingCover = new QLabel(bottomDeck);
    m_nowPlayingCover->setFixedSize(46, 46);
    m_nowPlayingCover->setAlignment(Qt::AlignCenter);
    m_nowPlayingCover->setText("♪");

    auto* leftInfoWidget = new QWidget(bottomDeck);
    leftInfoWidget->setMinimumWidth(155);
    leftInfoWidget->setMaximumWidth(270);
    auto* trackInfoLayout = new QVBoxLayout(leftInfoWidget);
    trackInfoLayout->setContentsMargins(0, 2, 0, 2);
    trackInfoLayout->setSpacing(2);
    m_nowPlayingTitle = new QLabel(MainWindow::tr("Ничего не играет"), leftInfoWidget);
    m_nowPlayingTitle->setObjectName("nowPlayingLabel");
    m_nowPlayingServiceBadge = new QLabel(MainWindow::tr("Выбери трек в списке или запусти «Мою волну»"), leftInfoWidget);
    m_nowPlayingServiceBadge->setObjectName("nowPlayingSubLabel");
    for (auto* label : {m_nowPlayingTitle, m_nowPlayingServiceBadge}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        label->setMaximumHeight(label->fontMetrics().lineSpacing() * 2 + 2);
    }
    trackInfoLayout->addWidget(m_nowPlayingTitle);
    trackInfoLayout->addWidget(m_nowPlayingServiceBadge);

    auto* transport = new QWidget(bottomDeck);
    transport->setMaximumWidth(720);
    auto* centerTransportColumn = new QVBoxLayout(transport);
    centerTransportColumn->setContentsMargins(0, 0, 0, 0);
    centerTransportColumn->setSpacing(3);

    auto* transportBtnsRow = new QHBoxLayout();
    transportBtnsRow->setContentsMargins(0, 0, 0, 0);
    transportBtnsRow->setSpacing(8);
    transportBtnsRow->setAlignment(Qt::AlignHCenter);

    m_deckShuffleBtn = new QToolButton(bottomDeck);
    m_deckShuffleBtn->setIcon(QIcon("assets/icons/shuffle.svg"));
    m_deckShuffleBtn->setProperty("paletteIcon", "assets/icons/shuffle.svg");
    m_deckShuffleBtn->setIconSize(QSize(15, 15));
    m_deckShuffleBtn->setFixedSize(30, 30);
    m_deckShuffleBtn->setCheckable(true);
    m_deckShuffleBtn->setChecked(m_settings.shuffleEnabled);
    m_deckShuffleBtn->setObjectName("trackActionBtn");
    m_deckShuffleBtn->setToolTip(MainWindow::tr("Перемешивание очереди (Shuffle)"));
    m_deckShuffleBtn->setCursor(Qt::PointingHandCursor);
    connect(m_deckShuffleBtn, &QToolButton::toggled, this, &MainWindow::onToggleDeckShuffle);

    auto* btnPrev = new QPushButton(QIcon("assets/icons/prev.svg"), "", bottomDeck);
    btnPrev->setObjectName("transportStepButton");
    btnPrev->setFixedSize(36, 36);
    btnPrev->setProperty("paletteIcon", "assets/icons/prev.svg");
    btnPrev->setIconSize(QSize(16, 16));
    btnPrev->setCursor(Qt::PointingHandCursor);
    btnPrev->setToolTip(MainWindow::tr("Предыдущий трек"));

    m_btnPlayPause = new QPushButton(bottomDeck);
    m_btnPlayPause->setObjectName("circularPlayPauseBtn");
    m_btnPlayPause->setFixedSize(44, 44);
    m_btnPlayPause->setIconSize(QSize(20, 20));
    m_btnPlayPause->setCursor(Qt::PointingHandCursor);
    m_btnPlayPause->setToolTip(MainWindow::tr("Играть / Пауза"));

    m_playBtnGlow = new QGraphicsDropShadowEffect(m_btnPlayPause);
    m_playBtnGlow->setBlurRadius(12);
    m_playBtnGlow->setOffset(0, 0);
    m_playBtnGlow->setColor(QColor(255, 143, 177, 110));
    m_btnPlayPause->setGraphicsEffect(m_playBtnGlow);

    auto* btnNext = new QPushButton(QIcon("assets/icons/next.svg"), "", bottomDeck);
    btnNext->setObjectName("transportStepButton");
    btnNext->setFixedSize(36, 36);
    btnNext->setProperty("paletteIcon", "assets/icons/next.svg");
    btnNext->setIconSize(QSize(16, 16));
    btnNext->setCursor(Qt::PointingHandCursor);
    btnNext->setToolTip(MainWindow::tr("Следующий трек"));

    m_repeatBtn = new QToolButton(bottomDeck);
    m_repeatBtn->setIcon(QIcon("assets/icons/repeat.svg"));
    m_repeatBtn->setIconSize(QSize(15, 15));
    m_repeatBtn->setFixedSize(30, 30);
    m_repeatBtn->setCheckable(true);
    m_repeatBtn->setObjectName("trackActionBtn");
    m_repeatBtn->setCursor(Qt::PointingHandCursor);
    connect(m_repeatBtn, &QToolButton::clicked, this, &MainWindow::onCycleRepeatMode);
    updateRepeatButtonVisual();

    auto* options = new QToolButton(bottomDeck);
    options->setObjectName("playbackActions");
    options->setText("⋯");
    options->setToolTip(tr("Действия воспроизведения"));
    options->setAccessibleName(options->toolTip());
    options->setFixedSize(36, 36);
    options->setPopupMode(QToolButton::InstantPopup);
    auto* playbackMenu = new QMenu(options);
    playbackMenu->addAction(tr("Стоп"), this, &MainWindow::onStopClicked);
    playbackMenu->addAction(tr("Умное перемешивание (Smart Shuffle)"), this, &MainWindow::onSmartShuffleClicked);
    playbackMenu->addSeparator();
    playbackMenu->addAction(tr("Перенос медиатеки"), this, &MainWindow::onOpenLibraryTransferDialog);
    options->setMenu(playbackMenu);

    connect(btnPrev, &QPushButton::clicked, this, &MainWindow::onPrevTrackClicked);
    connect(m_btnPlayPause, &QPushButton::clicked, this, &MainWindow::onPlayPauseClicked);
    connect(btnNext, &QPushButton::clicked, this, &MainWindow::onNextTrackClicked);

    transportBtnsRow->addWidget(m_deckShuffleBtn);
    transportBtnsRow->addWidget(btnPrev);
    transportBtnsRow->addWidget(m_btnPlayPause);
    transportBtnsRow->addWidget(btnNext);
    transportBtnsRow->addWidget(m_repeatBtn);
    transportBtnsRow->addWidget(options);

    auto* seekRow = new QHBoxLayout();
    seekRow->setContentsMargins(0, 0, 0, 0);
    seekRow->setSpacing(8);

    m_elapsedTimeLabel = new QLabel("00:00", bottomDeck);
    m_elapsedTimeLabel->setObjectName("timeCounterLabel");
    m_elapsedTimeLabel->setFixedWidth(38);
    m_elapsedTimeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    m_seekSlider = new QSlider(Qt::Horizontal, bottomDeck);
    m_seekSlider->setObjectName("trackSeekSlider");
    m_seekSlider->setRange(0, 1000);
    m_seekSlider->setValue(0);
    m_seekSlider->setMinimumWidth(116);
    m_seekSlider->setCursor(Qt::PointingHandCursor);
    m_seekSlider->setToolTip(tr("Перемотка трека (кликните или перетащите бегунок)"));


    m_totalTimeLabel = new QLabel("00:00", bottomDeck);
    m_totalTimeLabel->setObjectName("timeCounterLabel");
    m_totalTimeLabel->setFixedWidth(38);
    m_totalTimeLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    connect(m_seekSlider, &QSlider::sliderPressed, this, [this]() { m_isUserSeeking = true; });
    connect(m_seekSlider, &QSlider::sliderMoved, this, [this](int val) {
        uint64_t dur = (m_isPluginPlayback && m_playbackManager && m_playbackManager->activePlaybackState().durationMs > 0)
            ? m_playbackManager->activePlaybackState().durationMs
            : audio_get_duration_ms();
        if (dur == 0) dur = m_currentTrack.durationMs;
        if (dur > 0 && m_elapsedTimeLabel) {
            m_elapsedTimeLabel->setText(formatTimeMmSs((static_cast<uint64_t>(val) * dur) / 1000ULL));
        }
    });
    connect(m_seekSlider, &QSlider::sliderReleased, this, [this]() {
        m_isUserSeeking = false;
        uint64_t dur = (m_isPluginPlayback && m_playbackManager && m_playbackManager->activePlaybackState().durationMs > 0)
            ? m_playbackManager->activePlaybackState().durationMs
            : audio_get_duration_ms();
        if (dur == 0) dur = m_currentTrack.durationMs;
        if (dur > 0 && m_hasCurrentTrack) {
            uint64_t targetMs = (static_cast<uint64_t>(m_seekSlider->value()) * dur) / 1000ULL;
            requestUnifiedSeekMs(targetMs);
        }
    });

    seekRow->addWidget(m_elapsedTimeLabel);
    seekRow->addWidget(m_seekSlider, 1);
    seekRow->addWidget(m_totalTimeLabel);

    centerTransportColumn->addLayout(transportBtnsRow);
    centerTransportColumn->addLayout(seekRow);

    m_deckRadioBtn = new QToolButton(bottomDeck);
    m_deckRadioBtn->setIcon(QIcon("assets/icons/radio.svg"));
    m_deckRadioBtn->setProperty("paletteIcon", "assets/icons/radio.svg");
    m_deckRadioBtn->setIconSize(QSize(17, 17));
    m_deckRadioBtn->setFixedSize(32, 32);
    m_deckRadioBtn->setCursor(Qt::PointingHandCursor);
    m_deckRadioBtn->setObjectName("trackActionBtn");
    m_deckRadioBtn->setToolTip(MainWindow::tr("Запустить радио по текущему треку"));
    connect(m_deckRadioBtn, &QToolButton::clicked, this, [this]() {
        if (m_hasCurrentTrack) onStartTrackRadio(m_currentTrack);
    });

    m_deckHeartBtn = new QToolButton(bottomDeck);
    m_deckHeartBtn->setIcon(paletteIcon("assets/icons/heart_outline.svg", m_effectiveTextColor));
    m_deckHeartBtn->setIconSize(QSize(17, 17));
    m_deckHeartBtn->setFixedSize(32, 32);
    m_deckHeartBtn->setCursor(Qt::PointingHandCursor);
    m_deckHeartBtn->setObjectName("trackActionBtn");
    m_deckHeartBtn->setToolTip(tr("ЛКМ — В «Мне нравится» | ПКМ — Выбрать Яндекс или Spotify"));
    m_deckHeartBtn->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_deckHeartBtn, &QToolButton::clicked, this, [this]() {
        if (m_hasCurrentTrack) {
            onTrackLikeRequested(m_currentTrack, m_currentTrack.service);
        } else {
            showStatusToast(MainWindow::tr("Сначала выбери трек"));
        }
    });
    connect(m_deckHeartBtn, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (m_hasCurrentTrack) onHeartContextMenu(m_currentTrack, m_deckHeartBtn->mapToGlobal(pos));
    });

    m_deckPlusBtn = new QToolButton(bottomDeck);
    m_deckPlusBtn->setIcon(QIcon("assets/icons/plus.svg"));
    m_deckPlusBtn->setProperty("paletteIcon", "assets/icons/plus.svg");
    m_deckPlusBtn->setIconSize(QSize(17, 17));
    m_deckPlusBtn->setFixedSize(32, 32);
    m_deckPlusBtn->setCursor(Qt::PointingHandCursor);
    m_deckPlusBtn->setObjectName("trackActionBtn");
    m_deckPlusBtn->setToolTip(MainWindow::tr("Добавить текущий трек в плейлист"));
    connect(m_deckPlusBtn, &QToolButton::clicked, this, [this]() {
        if (m_hasCurrentTrack) {
            onAddToPlaylistMenu(m_currentTrack, m_deckPlusBtn->mapToGlobal(QPoint(0, -120)));
        } else {
            showStatusToast(MainWindow::tr("Сначала выбери трек"));
        }
    });

    m_volumeSlider = new QSlider(Qt::Horizontal, bottomDeck);
    m_volumeSlider->setRange(0, 1000);
    m_volumeSlider->setSingleStep(10);
    m_volumeSlider->setPageStep(50);
    m_volumeSlider->setValue(qBound(0, m_settings.volume, 1000));
    m_volumeSlider->setMinimumWidth(82);
    m_volumeSlider->setMaximumWidth(125);
    m_volumeSlider->setCursor(Qt::PointingHandCursor);
    m_volumeSlider->setToolTip(MainWindow::tr("Громкость (точная логарифмическая шкала, можно крутить колесо мыши)"));
    qApp->installEventFilter(this);

    m_volumePctLabel = new QLabel(QString("%1%").arg(qRound(m_settings.volume / 10.0)), bottomDeck);
    m_volumePctLabel->setObjectName("nowPlayingSubLabel");
    m_volumePctLabel->setFixedWidth(36);
    m_volumePctLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    connect(m_volumeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings.volume = val;
        applyLogarithmicVolume(val);
    });

    auto* deckTrack = new QHBoxLayout;
    deckTrack->setSpacing(10);
    deckTrack->addWidget(m_nowPlayingCover);
    deckTrack->addWidget(leftInfoWidget);
    deckTrack->addStretch();

    auto* deckTools = new QHBoxLayout;
    deckTools->setSpacing(4);
    deckTools->addStretch();
    deckTools->addWidget(m_deckHeartBtn);
    deckTools->addWidget(m_deckPlusBtn);
    deckTools->addWidget(m_deckRadioBtn);
    deckTools->addSpacing(8);
    deckTools->addWidget(m_volumeSlider);
    deckTools->addWidget(m_volumePctLabel);

    deckLayout->addLayout(deckTrack, 1);
    deckLayout->addWidget(transport, 2);
    deckLayout->addLayout(deckTools, 1);

    workspaceLayout->addWidget(m_topGlassBar);
    workspaceLayout->addWidget(m_mainSplitter, 1);
    workspaceLayout->addWidget(waveQuickBar);
    workspaceLayout->addWidget(bottomDeck);

    QWidget* rightEdgeBar = createRightEdgeBar();

    rootHLayout->addWidget(workspaceWidget, 1);
    rootHLayout->addWidget(rightEdgeBar);
    setCentralWidget(central);

    m_toastLabel = new QLabel(this);
    m_toastLabel->setObjectName("floatingToast");
    m_toastLabel->setAlignment(Qt::AlignCenter);
    m_toastLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_toastOpacity = new QGraphicsOpacityEffect(m_toastLabel);
    m_toastOpacity->setOpacity(0.0);
    m_toastLabel->setGraphicsEffect(m_toastOpacity);
    m_toastLabel->hide();

    m_toastHideTimer = new QTimer(this);
    m_toastHideTimer->setSingleShot(true);
    m_toastHideTimer->setInterval(2600);
    connect(m_toastHideTimer, &QTimer::timeout, this, [this]() {
        auto* fadeOut = new QPropertyAnimation(m_toastOpacity, "opacity", this);
        fadeOut->setDuration(250);
        fadeOut->setStartValue(m_toastOpacity->opacity());
        fadeOut->setEndValue(0.0);
        connect(fadeOut, &QPropertyAnimation::finished, m_toastLabel, &QWidget::hide);
        fadeOut->start(QAbstractAnimation::DeleteWhenStopped);
    });

    m_debugConsolePanel = new QWidget(this);
    m_debugConsolePanel->setObjectName("debugConsoleCard");
    m_debugConsolePanel->setFixedSize(560, 230);
    auto* consoleLayout = new QVBoxLayout(m_debugConsolePanel);
    consoleLayout->setContentsMargins(12, 8, 12, 10);
    consoleLayout->setSpacing(6);

    auto* consoleHeader = new QHBoxLayout();
    auto* consoleTitle = new QLabel(">_ Консоль отладки Melodia (Python / Rust / C++)", m_debugConsolePanel);
    consoleTitle->setObjectName("sectionSubHeader");

    auto* btnClearLog = new QPushButton(tr("Очистить"), m_debugConsolePanel);
    btnClearLog->setCursor(Qt::PointingHandCursor);
    connect(btnClearLog, &QPushButton::clicked, this, [this]() {
        if (m_debugLogView) m_debugLogView->clear();
    });

    auto* btnCloseLog = new QPushButton(QIcon("assets/icons/close.svg"), "", m_debugConsolePanel);
    btnCloseLog->setProperty("paletteIcon", "assets/icons/close.svg");
    btnCloseLog->setObjectName("iconOnlyBtn");
    btnCloseLog->setFixedSize(26, 26);
    btnCloseLog->setCursor(Qt::PointingHandCursor);
    connect(btnCloseLog, &QPushButton::clicked, this, &MainWindow::onToggleDebugConsole);

    consoleHeader->addWidget(consoleTitle);
    consoleHeader->addStretch();
    consoleHeader->addWidget(btnClearLog);
    consoleHeader->addWidget(btnCloseLog);

    m_debugLogView = new QPlainTextEdit(m_debugConsolePanel);
    m_debugLogView->setObjectName("debugConsoleOutput");
    m_debugLogView->setReadOnly(true);
    m_debugLogView->setMaximumBlockCount(400);

    consoleLayout->addLayout(consoleHeader);
    consoleLayout->addWidget(m_debugLogView, 1);
    m_debugConsolePanel->hide();



    updateTopProfileBadge();
}

void MainWindow::applyLogarithmicVolume(int sliderVal) {
    int clamped = qBound(0, sliderVal, 1000);
    double t = clamped / 1000.0;
    int pct = qBound(0, qRound(t * 100.0), 100);
    float perceptualGain = (clamped == 0)
        ? 0.0f
        : static_cast<float>((std::pow(10.0, t * 2.0) - 1.0) / 99.0);
    audio_set_volume(perceptualGain);
    if (m_spotifySoloist) m_spotifySoloist->setVolumePercent(pct);
    if (m_volumePctLabel) {
        m_volumePctLabel->setText(QString("%1%").arg(pct));
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::Enter:
    case QEvent::Leave:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
        if (!m_reduceMotion) {
            if (auto* button = qobject_cast<QAbstractButton*>(watched); button && isAncestorOf(button)) {
                const QColor color = m_effectiveTextColor;
                const int radius = qBound(8, static_cast<int>(m_settings.panelRadius * 0.72), 14);
                const bool keyboardActivation = event->type() == QEvent::KeyRelease &&
                    (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Space ||
                     static_cast<QKeyEvent*>(event)->key() == Qt::Key_Return);
                const bool activated = keyboardActivation || (event->type() == QEvent::MouseButtonRelease &&
                    static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton && button->underMouse());
                QTimer::singleShot(0, button, [button, color, radius, activated] {
                    UiMotion::feedback(button, color, radius, activated);
                });
            }
        }
        break;
    case QEvent::Resize:
    case QEvent::LayoutRequest:
        if (watched == m_headerNavigation && m_navigationHighlight) {
            const bool layoutChanged = event->type() == QEvent::LayoutRequest;
            QTimer::singleShot(0, this, [this, layoutChanged] { syncNavigationHighlight(layoutChanged); });
        }
        break;
    default:
        break;
    }
    if (m_albumHeading && event->type() == QEvent::Resize && watched == m_trackListWidget->viewport()) {
        m_albumHeading->setVisible(static_cast<QResizeEvent*>(event)->size().width() >= 700);
    }
    if (watched == m_topGlassBar && event->type() == QEvent::Resize && m_topNicknameBtn) {
        auto* layout = qobject_cast<QGridLayout*>(m_topGlassBar->layout());
        const int singleRowWidth = m_headerNavigation->sizeHint().width() + m_headerSearch->minimumSizeHint().width() +
            m_topNicknameBtn->sizeHint().width() + layout->contentsMargins().left() +
            layout->contentsMargins().right() + 2 * layout->horizontalSpacing();
        const bool compact = static_cast<QResizeEvent*>(event)->size().width() < singleRowWidth;
        int row, column, rowSpan, columnSpan;
        layout->getItemPosition(layout->indexOf(m_headerSearch), &row, &column, &rowSpan, &columnSpan);
        if (compact && row == 0) layout->addWidget(m_headerSearch, 1, 0, 1, 3);
        if (!compact && row == 1) layout->addWidget(m_headerSearch, 0, 1);
    }
    if (watched == m_centerStack && m_centerStack && event->type() == QEvent::Resize) {
        if (auto* overlay = m_centerStack->findChild<QWidget*>("pageTransition", Qt::FindDirectChildrenOnly))
            overlay->setGeometry(QRect(QPoint(), static_cast<QResizeEvent*>(event)->size()));
    }
    if (watched == m_trackListWidget && event->type() == QEvent::Resize && m_artistPreview) {
        const auto width = m_trackListWidget->contentsRect().width();
        const QSize grid(qMax(1, (width - 4) / 2), 56);
        if (m_trackListWidget->gridSize() != grid) m_trackListWidget->setGridSize(grid);
    }
    if (watched == m_volumeSlider && event->type() == QEvent::Wheel) {
        auto* we = static_cast<QWheelEvent*>(event);
        int delta = we->angleDelta().y();
        if (delta != 0) {
            int step = (we->modifiers() & Qt::ShiftModifier) ? 2 : 10;
            int nextVal = qBound(0, m_volumeSlider->value() + (delta > 0 ? step : -step), 1000);
            m_volumeSlider->setValue(nextVal);
            we->accept();
            return true;
        }
    }
    if (watched == m_seekSlider && event->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton && m_seekSlider->width() > 0) {
            m_isUserSeeking = true;
            double ratio = qBound(0.0, me->position().x() / static_cast<double>(m_seekSlider->width()), 1.0);
            int targetVal = qRound(ratio * 1000.0);
            m_seekSlider->setValue(targetVal);
            uint64_t dur = (m_isPluginPlayback && m_playbackManager && m_playbackManager->activePlaybackState().durationMs > 0)
                ? m_playbackManager->activePlaybackState().durationMs
                : audio_get_duration_ms();
            if (dur == 0) dur = m_currentTrack.durationMs;
            if (dur > 0 && m_elapsedTimeLabel) {
                m_elapsedTimeLabel->setText(formatTimeMmSs((static_cast<uint64_t>(targetVal) * dur) / 1000ULL));
            }
        }
    }
    if (event->type() == QEvent::Wheel && !m_reduceMotion) {
        auto* widget = qobject_cast<QWidget*>(watched);
        auto* wheel = static_cast<QWheelEvent*>(event);
        for (auto* parent = widget; parent && parent != this; parent = parent->parentWidget()) {
            if (qobject_cast<QComboBox*>(parent) || qobject_cast<QAbstractSpinBox*>(parent) ||
                qobject_cast<QAbstractSlider*>(parent)) break;
            auto* area = qobject_cast<QAbstractScrollArea*>(parent);
            if (!area || area->window() != this) continue;
            const auto delta = wheel->angleDelta();
            const bool horizontal = (wheel->modifiers() & Qt::ShiftModifier) ||
                qAbs(delta.x()) > qAbs(delta.y()) ||
                area->verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff;
            auto* bar = horizontal ? area->horizontalScrollBar() : area->verticalScrollBar();
            auto* animation = bar->findChild<QPropertyAnimation*>("wheelMotion", Qt::FindDirectChildrenOnly);
            if (!wheel->pixelDelta().isNull()) {
                if (animation) animation->stop();
                break;
            }
            const auto ticks = horizontal && delta.x() != 0 ? delta.x() : delta.y();
            if (bar->maximum() <= bar->minimum() || !ticks || bar->isSliderDown()) continue;
            if (!animation) {
                animation = new QPropertyAnimation(bar, "value", bar);
                animation->setObjectName("wheelMotion");
                animation->setDuration(175);
                animation->setEasingCurve(QEasingCurve::OutCubic);
                connect(bar, &QScrollBar::sliderPressed, animation, &QPropertyAnimation::stop);
            }
            const int value = bar->value();
            const int pending = animation->state() == QAbstractAnimation::Running
                ? animation->endValue().toInt() : value;
            const int origin = (pending - value) * ticks < 0 ? pending : value;
            const int distance = qRound(ticks / 120.0 * 3 * qMax(1, bar->singleStep()));
            const int destination = qBound(bar->minimum(), origin - distance, bar->maximum());
            if (destination == value && pending == value) continue;
            animation->stop();
            animation->setStartValue(value);
            animation->setEndValue(destination);
            animation->start();
            wheel->accept();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::updateTopProfileBadge() {
    if (!m_topNicknameBtn) return;
    const auto name = m_settings.userNickname.isEmpty() ? tr("Профиль") : m_settings.userNickname;
    m_topNicknameBtn->setText(m_topNicknameBtn->fontMetrics().elidedText(name, Qt::ElideRight, 96));
    m_topNicknameBtn->setAccessibleName(name);
    m_topNicknameBtn->setToolTip(tr("Открыть профиль слушателя и Discord Rich Presence") + "\n" + name);
    m_topNicknameBtn->setIcon(SettingsDialog::createCircularAvatarPixmap(m_settings.userAvatarPath, 30,
                                                                          m_settings.accentColor));
}

QWidget* MainWindow::createRightEdgeBar() {
    auto* edgeBar = new QWidget(this);
    edgeBar->setObjectName("rightEdgeControlBar");
    edgeBar->setFixedWidth(48);

    auto* layout = new QVBoxLayout(edgeBar);
    layout->setContentsMargins(5, 10, 5, 10);
    layout->setSpacing(8);

    auto makeEdgeButton = [edgeBar](const QString& svgPath, const QString& tooltip, const QString& objName = "edgeBarBtn") {
        auto* btn = new QToolButton(edgeBar);
        btn->setIcon(QIcon(svgPath));
        btn->setProperty("paletteIcon", svgPath);
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(36, 36);
        btn->setToolTip(tooltip);
        btn->setObjectName(objName);
        btn->setCursor(Qt::PointingHandCursor);
        return btn;
    };

    auto* btnClose = makeEdgeButton("assets/icons/close.svg", MainWindow::tr("Закрыть / В трей"), "edgeCloseBtn");
    auto* btnMax = makeEdgeButton("assets/icons/maximize.svg", MainWindow::tr("Развернуть / Восстановить окно"));
    auto* btnMin = makeEdgeButton("assets/icons/minimize.svg", MainWindow::tr("Свернуть на панель задач"));
    auto* btnTray = makeEdgeButton("assets/icons/tray.svg", tr("Свернуть в системный трей"));

    connect(btnClose, &QToolButton::clicked, this, &QWidget::close);
    connect(btnMax, &QToolButton::clicked, this, &MainWindow::onToggleMaximize);
    connect(btnMin, &QToolButton::clicked, this, &MainWindow::onMinimizeToTaskbar);
    connect(btnTray, &QToolButton::clicked, this, &MainWindow::onMinimizeToTray);

    m_consoleToggleBtn = makeEdgeButton("assets/icons/console.svg", MainWindow::tr("Консоль живых логов Python / Rust / C++"), "edgeConsoleBtn");
    m_consoleToggleBtn->setCheckable(true);
    connect(m_consoleToggleBtn, &QToolButton::clicked, this, &MainWindow::onToggleDebugConsole);

    m_edgeGearBtn = makeEdgeButton("assets/icons/gear.svg", MainWindow::tr("Настройки Melodia (встроенный экран)"), "edgeGearBtn");
    m_edgeGearBtn->setCheckable(true);
    connect(m_edgeGearBtn, &QToolButton::clicked, this, [this]() { onOpenSettingsModal(0); });

    layout->addWidget(btnClose);
    layout->addWidget(btnMax);
    layout->addWidget(btnMin);
    layout->addWidget(btnTray);
    layout->addStretch();
    layout->addWidget(m_consoleToggleBtn);
    layout->addWidget(m_edgeGearBtn);

    return edgeBar;
}

void MainWindow::setupSystemTray() {
    m_trayIcon = new QSystemTrayIcon(QIcon("assets/app_icon_small.png"), this);
    m_trayIcon->setToolTip("Melodia (Мелодия) 1.0.0");

    auto* trayMenu = new QMenu(this);
    auto* nowPlaying = trayMenu->addAction(MainWindow::tr("Ничего не играет"));
    nowPlaying->setEnabled(false);
    trayMenu->addSeparator();
    connect(trayMenu, &QMenu::aboutToShow, this, [this, nowPlaying] {
        const auto info = m_hasCurrentTrack ? m_currentTrack.artist + " — " + m_currentTrack.title
                                           : MainWindow::tr("Ничего не играет");
        nowPlaying->setText(QFontMetrics(font()).elidedText(info, Qt::ElideRight, 270));
    });
    auto* actShow = trayMenu->addAction(QIcon("assets/app_icon.ico"), MainWindow::tr("Открыть Melodia"));
    auto* actWave = trayMenu->addAction(QIcon("assets/icons/wave.svg"), MainWindow::tr("Запустить «Мою волну»"));
    trayMenu->addSeparator();
    m_trayPlayPauseAction = trayMenu->addAction(QIcon("assets/icons/play.svg"), MainWindow::tr("Play / Pause"));
    auto* actPlayPause = m_trayPlayPauseAction;
    auto* actNext = trayMenu->addAction(QIcon("assets/icons/next.svg"), MainWindow::tr("Следующий трек"));
    auto* actPrev = trayMenu->addAction(QIcon("assets/icons/prev.svg"), MainWindow::tr("Предыдущий трек"));
    trayMenu->addSeparator();
    auto* actSettings = trayMenu->addAction(QIcon("assets/icons/gear.svg"), MainWindow::tr("Настройки Melodia..."));
    trayMenu->addSeparator();
    auto* actQuit = trayMenu->addAction(QIcon("assets/icons/close.svg"), MainWindow::tr("Полный выход"));

    connect(actShow, &QAction::triggered, this, &MainWindow::onRestoreFromTrayOrTaskbar);
    connect(actWave, &QAction::triggered, this, [this]() { onRestoreFromTrayOrTaskbar(); onTriggerWaveStream("All"); });
    connect(actPlayPause, &QAction::triggered, this, &MainWindow::onPlayPauseClicked);
    connect(actNext, &QAction::triggered, this, &MainWindow::onNextTrackClicked);
    connect(actPrev, &QAction::triggered, this, &MainWindow::onPrevTrackClicked);
    connect(actSettings, &QAction::triggered, this, [this]() { onRestoreFromTrayOrTaskbar(); onOpenSettingsModal(0); });
    connect(actQuit, &QAction::triggered, this, [this]() {
        m_forceQuit = true;
        close();
    });

    connect(m_trayIcon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
            if (isVisible() && !isMinimized()) {
                onMinimizeToTray();
            } else {
                onRestoreFromTrayOrTaskbar();
            }
        }
    });

    m_trayIcon->setContextMenu(trayMenu);
    m_trayIcon->show();
}

// ==================== ПАРСИНГ И ОТРИСОВКА КАРТОЧЕК ТРЕКОВ ====================

QList<TrackItemData> MainWindow::parsePyTrackList(const py::list& pyTracks) {
    QList<TrackItemData> list;
    for (auto item : pyTracks) {
        if (!py::isinstance<py::dict>(item)) continue;
        py::dict d = py::cast<py::dict>(item);
        TrackItemData t;
        t.trackId = QString::fromStdString(d.contains("track_id") ? py::str(d["track_id"]).cast<std::string>() : "");
        t.title = QString::fromStdString(d.contains("title") ? py::str(d["title"]).cast<std::string>() : "Unknown");
        t.artist = QString::fromStdString(d.contains("artist") ? py::str(d["artist"]).cast<std::string>() : "Unknown");
        t.genre = QString::fromStdString(d.contains("genre") ? py::str(d["genre"]).cast<std::string>() : "");
        t.url = QString::fromStdString(d.contains("url") ? py::str(d["url"]).cast<std::string>() : "");
        t.service = QString::fromStdString(d.contains("service") ? py::str(d["service"]).cast<std::string>() : "Yandex");
        t.coverPath = QString::fromStdString(d.contains("cover_path") ? py::str(d["cover_path"]).cast<std::string>() : "");
        t.coverUrl = QString::fromStdString(d.contains("cover_url") ? py::str(d["cover_url"]).cast<std::string>() : "");
        if (d.contains("album_id")) t.albumId = QString::fromStdString(py::str(d["album_id"]).cast<std::string>());
        if (d.contains("album")) t.albumName = QString::fromStdString(py::str(d["album"]).cast<std::string>());
        t.durationMs = d.contains("duration_ms") ? d["duration_ms"].cast<uint64_t>() : 0;
        t.likedYm = d.contains("liked_ym") ? d["liked_ym"].cast<bool>() : false;
        t.likedSp = d.contains("liked_sp") ? d["liked_sp"].cast<bool>() : false;
        if (d.contains("spotify_uri")) t.spotifyUri = QString::fromStdString(d["spotify_uri"].cast<std::string>());
        if (d.contains("sources")) {
            const auto sources = d["sources"].cast<py::dict>();
            for (const auto& entry : sources) {
                const auto source = py::reinterpret_borrow<py::dict>(entry.second);
                t.sources.insert(QString::fromStdString(entry.first.cast<std::string>()),
                                 {QString::fromStdString(source["track_id"].cast<std::string>()),
                                  QString::fromStdString(source["url"].cast<std::string>())});
            }
        }
        list.append(t);
    }
    return list;
}

py::dict MainWindow::trackDataToPyDict(const TrackItemData& t) {
    py::dict d;
    d["track_id"] = t.trackId.toStdString();
    d["title"] = t.title.toStdString();
    d["artist"] = t.artist.toStdString();
    d["genre"] = t.genre.toStdString();
    d["url"] = t.url.toStdString();
    d["service"] = t.service.toStdString();
    d["cover_path"] = t.coverPath.toStdString();
    d["cover_url"] = t.coverUrl.toStdString();
    d["album_id"] = t.albumId.toStdString();
    d["album"] = t.albumName.toStdString();
    d["duration_ms"] = t.durationMs;
    d["liked_ym"] = t.likedYm;
    d["liked_sp"] = t.likedSp;
    d["spotify_uri"] = t.spotifyUri.toStdString();
    if (!t.sources.isEmpty()) {
        py::dict sources;
        for (auto it = t.sources.cbegin(); it != t.sources.cend(); ++it) {
            py::dict source;
            source["track_id"] = it->trackId.toStdString();
            source["url"] = it->url.toStdString();
            sources[py::str(it.key().toStdString())] = source;
        }
        d["sources"] = sources;
    }
    return d;
}

void MainWindow::populateTrackList(const QList<TrackItemData>& tracks, const QString& headerCaption,
                                   bool showPlaylistToolbar, bool keepSettingsOpen, bool artistPreview) {
    m_showingWave = false;
    m_isRemoteSearchActive = false;
    m_catalogBar->hide();
    m_catalogProfile->hide();
    m_catalogSpace->hide();
    UiMotion::stop(m_catalogItems, "releaseListHeight");
    m_catalogItems->hide();
    m_artistAlbumToggle->hide();
    m_artistAlbums.clear();
    m_artistAlbumsExpanded = false;
    m_catalogMessage->hide();
    const bool settingsOpen = keepSettingsOpen && m_centerStack->currentIndex() == 2;
    if (!settingsOpen) {
        m_centerStack->setCurrentIndex(0);
    }
    if (!headerCaption.isEmpty() && m_trackListHeaderLabel) {
        if (!settingsOpen) m_trackListHeaderLabel->setText(headerCaption);
        m_currentHeaderPlaylistTitle = headerCaption;
    }
    if (m_playlistHeaderActions) {
        m_playlistHeaderActions->setVisible(!settingsOpen && showPlaylistToolbar && !tracks.isEmpty());
    }

    m_artistPreview = artistPreview;
    m_allLoadedTracks = tracks;
    m_displayedTracks = tracks;
    m_renderedTrackCount = 0;

    m_pendingCoverRows.clear();
    m_queuedOrLoadedCoverRows.clear();

    m_trackListWidget->setUpdatesEnabled(false);
    m_trackListWidget->clear();
    m_trackListWidget->setUpdatesEnabled(true);
    applyCatalogTrackLayout();

    if (m_emptyStateWidget) {
        bool isEmpty = tracks.isEmpty();
        m_trackListLane->setVisible(!isEmpty);
        m_emptyStateWidget->setVisible(isEmpty);
    }

    if (!tracks.isEmpty()) {
        appendNextTrackPage(70);
    }
}

void MainWindow::applyCatalogTrackLayout() {
    m_trackListWidget->setViewMode(m_artistPreview ? QListView::IconMode : QListView::ListMode);
    m_trackListWidget->setFlow(m_artistPreview ? QListView::LeftToRight : QListView::TopToBottom);
    m_trackListWidget->setWrapping(m_artistPreview);
    m_trackListWidget->setMovement(QListView::Static);
    m_trackListWidget->setResizeMode(m_artistPreview ? QListView::Adjust : QListView::Fixed);
    m_trackListWidget->setVerticalScrollBarPolicy(m_artistPreview ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    m_trackListWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_trackListWidget->setGridSize(m_artistPreview
        ? QSize(qMax(1, (m_trackListWidget->contentsRect().width() - 4) / 2), 56) : QSize());
    const int trackListHeight = m_artistPreview
        ? ((qMin(6, m_displayedTracks.size()) + 1) / 2) * 56 + 8 : QWIDGETSIZE_MAX;
    m_trackListWidget->setMaximumHeight(trackListHeight);
    m_trackListLane->setMaximumHeight(trackListHeight);
    m_libraryHeading->setVisible(!m_artistPreview);
}

void MainWindow::appendNextTrackPage(int batchSize, bool selectActive) {
    const auto visibleTrackCount = m_artistPreview ? qMin(6, m_displayedTracks.size()) : m_displayedTracks.size();
    if (m_renderedTrackCount >= visibleTrackCount) return;

    int startIdx = m_renderedTrackCount;
    int endIdx = qMin(visibleTrackCount, startIdx + batchSize);
    int activeRow = -1;

    m_trackListWidget->setUpdatesEnabled(false);
    for (int i = startIdx; i < endIdx; ++i) {
        const TrackItemData& t = m_displayedTracks[i];
        auto* item = new QListWidgetItem();
        item->setSizeHint(QSize(m_artistPreview ? m_trackListWidget->gridSize().width() : 0, 56));

        auto* rowWidget = new TrackRowWidget(t, m_settings.accentColor, m_effectiveTextColor, m_trackListWidget);
        bool isCurrent = m_hasCurrentTrack && t.matches(m_currentTrack);

        if (isCurrent) {
            rowWidget->setPlaybackState(true, m_isPaused, m_settings.accentColor, m_effectiveTextColor);
            activeRow = i;
        }

        connect(rowWidget, &TrackRowWidget::likeClicked, this, &MainWindow::onTrackLikeRequested);
        connect(rowWidget, &TrackRowWidget::playbackRequested, this, [this, item] {
            onTrackItemClicked(item);
        });
        connect(rowWidget, &TrackRowWidget::heartContextMenuRequested, this, &MainWindow::onHeartContextMenu);
        connect(rowWidget, &TrackRowWidget::addToPlaylistMenuRequested, this, &MainWindow::onAddToPlaylistMenu);
        connect(rowWidget, &TrackRowWidget::radioRequested, this, &MainWindow::onStartTrackRadio);
        connect(rowWidget, &TrackRowWidget::downloadRequested, this, &MainWindow::onDownloadTrackRequested);

        m_trackListWidget->addItem(item);
        m_trackListWidget->setItemWidget(item, rowWidget);
    }

    if (selectActive && activeRow >= 0) {
        m_trackListWidget->blockSignals(true);
        m_trackListWidget->setCurrentRow(activeRow);
        m_trackListWidget->blockSignals(false);
    }

    m_renderedTrackCount = endIdx;
    m_trackListWidget->setUpdatesEnabled(true);

    scheduleLazyCoverLoadForRange(startIdx, endIdx - 1);
}

void MainWindow::onTrackListScrolled(int value) {
    QScrollBar* sb = m_trackListWidget->verticalScrollBar();
    if (!sb || m_artistPreview) return;
    if (sb->maximum() > 0 && value >= sb->maximum() - 220) {
        if (m_renderedTrackCount < m_displayedTracks.size()) {
            appendNextTrackPage(70);
        }
    }
    const int firstApprox = qMax(0, value / 56);
    scheduleLazyCoverLoadForRange(firstApprox, qMin(m_renderedTrackCount - 1, firstApprox + 35));
}

void MainWindow::scheduleLazyCoverLoadForRange(int startRow, int endRow) {
    if (startRow > endRow) return;
    int hi = qMin(endRow, m_trackListWidget->count() - 1);
    for (int r = qMax(0, startRow); r <= hi; ++r) {
        if (m_queuedOrLoadedCoverRows.contains(r)) continue;
        QListWidgetItem* item = m_trackListWidget->item(r);
        auto* rowW = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(item));
        if (!rowW) continue;

        rowW->tryLoadLocalCoverNow();
        if (rowW->isCoverReady()) {
            m_queuedOrLoadedCoverRows.insert(r);
            continue;
        }
        if (!rowW->trackData().coverUrl.isEmpty()) {
            m_queuedOrLoadedCoverRows.insert(r);
            m_pendingCoverRows.enqueue(r);
        }
    }
    pumpLazyCoverQueue();
}

void MainWindow::pumpLazyCoverQueue() {
    if (!m_coverNam) return;
    while (m_activeCoverDownloads < 6 && !m_pendingCoverRows.isEmpty()) {
        int row = m_pendingCoverRows.dequeue();
        if (row < 0 || row >= m_trackListWidget->count()) continue;
        QListWidgetItem* item = m_trackListWidget->item(row);
        auto* rowW = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(item));
        if (!rowW || rowW->isCoverReady()) continue;

        const auto imageUrl = CoverImage::remoteUrl(rowW->trackData().coverUrl);
        if (imageUrl.isEmpty()) continue;
        const auto urlStr = imageUrl.toString();
        QPixmap prefetched;
        if (QPixmapCache::find(urlStr, &prefetched)) {
            rowW->setCoverPixmap(prefetched);
            continue;
        }

        QDir().mkpath("assets/covers/cache");
        QByteArray hash = QCryptographicHash::hash(urlStr.toUtf8(), QCryptographicHash::Md5).toHex().left(14);
        QString localCachePath = QString("assets/covers/cache/qt_%1.jpg").arg(QString::fromLatin1(hash));
        if (QFile::exists(localCachePath)) {
            QPixmap px(localCachePath);
            if (!px.isNull()) {
                rowW->setCoverPixmap(px, localCachePath);
                continue;
            }
        }

        m_activeCoverDownloads++;
        QNetworkRequest req{QUrl(urlStr)};
        req.setTransferTimeout(5000);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setRawHeader("User-Agent", "Melodia/4.0 (Windows NT 10.0; Win64; x64)");

        auto* reply = m_coverNam->get(req);
        CoverImage::limitDownload(reply);
        connect(reply, &QNetworkReply::finished, this, [this, reply, widget = QPointer<TrackRowWidget>(rowW),
                                                       localCachePath, urlStr] {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
                --m_activeCoverDownloads;
                pumpLazyCoverQueue();
                return;
            }
            CoverImage::decode(reply->readAll(), this, [this, widget, localCachePath, urlStr](const QImage& decoded) {
                --m_activeCoverDownloads;
                if (!decoded.isNull()) {
                    const auto cover = QPixmap::fromImage(decoded);
                    QPixmapCache::insert(urlStr, cover);
                    QSaveFile file(localCachePath);
                    if (file.open(QIODevice::WriteOnly) && decoded.save(&file, "JPEG")) file.commit();
                    if (widget) widget->setCoverPixmap(cover, localCachePath, true);
                }
                pumpLazyCoverQueue();
            });
        });
    }
}

void MainWindow::syncNavigationHighlight(bool animated) {
    if (!m_navigationHighlight) return;
    QAbstractButton* selected = nullptr;
    for (auto* button : {m_tabYandexBtn, m_tabSpotifyBtn, m_tabLocalBtn, m_tabPlaylistsBtn, m_mergeLibraryBtn}) {
        if (button && button->isChecked()) {
            selected = button;
            break;
        }
    }
    static_cast<NavigationHighlight*>(m_navigationHighlight)->select(selected, animated);
}

void MainWindow::animatePageTransition() {
    if (!m_centerStack) return;
    if (m_reduceMotion || !m_centerStack->isVisible()) {
        if (m_pageTransition) {
            UiMotion::stop(m_pageTransition, "surfaceReveal");
            m_pageTransition->hide();
            m_pageTransition->setObjectName({});
        }
        return;
    }
    if (!m_pageTransition) m_pageTransition = new PageTransition(m_settings.bgColor, m_centerStack);
    auto* overlay = static_cast<PageTransition*>(m_pageTransition);
    const int initialAlpha = overlay->isVisible() ? qMax(24, overlay->alpha()) : 44;
    overlay->setColor(m_settings.bgColor);
    overlay->setObjectName("pageTransition");
    overlay->setGeometry(m_centerStack->contentsRect());
    overlay->show();
    overlay->raise();
    UiMotion::animate(overlay, "surfaceReveal", initialAlpha, 0, 165,
        [overlay](const QVariant& value) { overlay->setAlpha(value.toInt()); },
        [overlay] {
            overlay->hide();
            overlay->setObjectName({});
        });
}

void MainWindow::syncPlayPauseButtons(bool isPlayingOrBuffering) {
    if (m_visualTimer) {
        if (isPlayingOrBuffering && !m_reduceMotion) {
            if (!m_visualTimer->isActive()) m_visualTimer->start();
        } else {
            m_visualTimer->stop();
        }
    }
    if (m_btnPlayPause) {
        m_btnPlayPause->setIcon(QIcon(createTintedPlayPauseIcon(isPlayingOrBuffering, contrastColorForFill(m_settings.accentColor))));
    }
    if (m_trayPlayPauseAction) {
        m_trayPlayPauseAction->setIcon(QIcon(isPlayingOrBuffering ? "assets/icons/pause.svg" : "assets/icons/play.svg"));
        m_trayPlayPauseAction->setText(isPlayingOrBuffering ? MainWindow::tr("Пауза") : MainWindow::tr("Воспроизвести"));
    }
}

void MainWindow::updateActiveTrackVisuals() {
    for (int i = 0; i < m_trackListWidget->count(); ++i) {
        QListWidgetItem* item = m_trackListWidget->item(i);
        if (auto* w = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(item))) {
            const TrackItemData& td = w->trackData();
            const TrackItemData& activeRef = m_hasPendingPluginTrack ? m_pendingPluginTrack : m_currentTrack;
            bool isCurrent = (m_hasCurrentTrack || m_hasPendingPluginTrack) && td.matches(activeRef);
            w->setPlaybackState(isCurrent, m_isPaused, m_settings.accentColor, m_effectiveTextColor);
            if (isCurrent && !item->isHidden() && !m_isRemoteSearchActive && m_trackListWidget->currentRow() != i) {
                m_trackListWidget->blockSignals(true);
                m_trackListWidget->setCurrentRow(i);
                m_trackListWidget->blockSignals(false);
            }
        }
    }

    uint32_t st = audio_get_state();
    bool spPlaying = m_isPluginPlayback && m_playbackManager && m_playbackManager->activePlaybackState().isPlaying;
    bool playingOrBuffering = m_hasCurrentTrack && !m_isPaused &&
        (spPlaying || st == 1 || st == 2 || audio_is_playing() || m_isLoadingTrack.load());
    syncPlayPauseButtons(playingOrBuffering);
}

void MainWindow::setPlaybackStatusText(const QString& text) {
    if (m_playbackStatusLabel && m_playbackStatusLabel->text() != text) {
        m_playbackStatusLabel->setText(text);
    }
}

// ==================== ПЛАВНЫЕ 60 FPS ДЛЯ ВИЗУАЛИЗАТОРА И ЭКВАЛАЙЗЕРА ОБЛОЖКИ ====================

void MainWindow::onVisualAnimationTick() {
    uint32_t rustState = audio_get_state();
    bool rustPlayingNow = (rustState == 2) || audio_is_playing();
    bool spPlayingNow = m_isPluginPlayback && m_playbackManager && m_playbackManager->activePlaybackState().isPlaying;

    if (m_hasCurrentTrack && (rustPlayingNow || spPlayingNow) && !m_isPaused) {
        m_animPhase += 0.14f;
        int curRow = m_trackListWidget->currentRow();
        if (curRow >= 0 && curRow < m_trackListWidget->count()) {
            if (auto* w = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(m_trackListWidget->item(curRow)))) {
                if (w->isCurrentTrack()) {
                    w->setEqualizerPhase(m_animPhase);
                }
            }
        }
    }
}

// ==================== ТАЙМЕР ДВИЖКА (180 МС), ПРОГРЕСС-БАР И АВТОПЕРЕКЛЮЧЕНИЕ ====================

void MainWindow::onEngineStateTick() {
    if (m_debugConsolePanel && m_debugConsolePanel->isVisible()) {
        if (++m_logPollCounter >= 5) {
            m_logPollCounter = 0;
            pollPythonDebugLogs();
        }
    }

    if (m_isPluginPlayback) {
        return;
    }

    uint32_t rustState = audio_get_state(); // 0=Idle, 1=Buffering, 2=Playing, 3=Paused, 4=Finished, 5=Error
    uint32_t seekSt = audio_get_seek_status(); // 0=None, 1=Pending, 2=Confirmed, 3=Failed
    bool rustPlayingNow = (rustState == 2) || audio_is_playing();
    uint64_t rustPosMs = audio_get_position_ms();
    uint64_t rustDurMs = audio_get_duration_ms();
    if (rustDurMs == 0) rustDurMs = m_currentTrack.durationMs;
    qint64 nowMs = QDateTime::currentMSecsSinceEpoch();

    bool holdSeekSlider = false;
    if (m_uiSeekIgnoreUntilMs > 0) {
        if (seekSt == 2) {
            m_uiSeekIgnoreUntilMs = 0;
        } else if (seekSt == 3 || nowMs >= m_uiSeekIgnoreUntilMs) {
            m_uiSeekIgnoreUntilMs = 0;
            if (seekSt == 3) {
                showStatusToast(tr("Не удалось выполнить перемотку на выбранную позицию"));
            }
        } else {
            holdSeekSlider = true;
        }
    }

    if (m_hasCurrentTrack && m_seekSlider && !m_isUserSeeking && !holdSeekSlider) {
        if (m_elapsedTimeLabel) m_elapsedTimeLabel->setText(formatTimeMmSs(rustPosMs));
        if (m_totalTimeLabel) m_totalTimeLabel->setText(formatTimeMmSs(rustDurMs));
        if (rustDurMs > 0) {
            int sliderPos = qBound(0, static_cast<int>((rustPosMs * 1000ULL) / rustDurMs), 1000);
            m_seekSlider->setValue(sliderPos);
        } else {
            m_seekSlider->setValue(0);
        }
    }

    if (m_isLoadingTrack.load()) {
        if (rustState == 1) {
            setPlaybackStatusText(MainWindow::tr("Буферизация..."));
        } else if (rustState == 2 || (rustPlayingNow && rustPosMs > 0)) {
            m_isLoadingTrack.store(false);
            m_hasStartedPlaying = true;
            m_trackStartTimestampMs = nowMs;
            m_homePage->recordPlayback(m_currentTrack);
            if (const auto resumeAt = std::exchange(m_nativeResumePositionMs, 0); resumeAt > 0) {
                requestUnifiedSeekMs(resumeAt);
            }
            if (!m_loggedStartupLatency) {
                m_loggedStartupLatency = true;
                uint64_t latMs = audio_get_startup_latency_ms();
                appendDebugLog(QString("[RustAudio] Старт воспроизведения за %1 мс (64 КБ prebuffer + Biquad DSP)").arg(latMs));
            }
            setPlaybackStatusText(MainWindow::tr("Воспроизведение"));
            if (!m_nowPlayingServiceBadge->text().contains("Резервный поток")) {
                m_nowPlayingServiceBadge->setText(
                    QString("%1  •  %2").arg(m_currentTrack.artist, m_currentTrack.service)
                );
            }
            updateActiveTrackVisuals();
        } else if (rustState == 5) {
            handleNativePlaybackFailure(MainWindow::tr("Ошибка сети или декодирования аудиопотока"));
        } else if (m_loadingStartTimestampMs > 0 && (nowMs - m_loadingStartTimestampMs > 8500)) {
            handleNativePlaybackFailure(MainWindow::tr("Превышено время ожидания аудиопотока"));
        }
        m_lastRustState = rustState;
        return;
    }

    if (m_hasCurrentTrack && m_hasStartedPlaying && !m_isPaused) {
        const bool truncated = rustState == 4 && m_currentTrack.service == "Yandex" &&
            m_currentTrack.durationMs > rustPosMs && m_currentTrack.durationMs - rustPosMs > 5000;
        if (rustState == 5 || truncated) {
            if (seekSt == 3) m_nativePlaybackRetried = true;
            handleNativePlaybackFailure(MainWindow::tr("Поток прерван из-за ошибки сети"), rustPosMs);
        } else if (rustState == 4) {
            m_hasStartedPlaying = false;
            m_lastRustState = rustState;
            onTrackFinishedAutoAdvance();
            return;
        }
        if (rustState == 2) {
            setPlaybackStatusText(MainWindow::tr("Воспроизведение"));

            // Предзагрузка следующего трека из независимой очереди m_playQueue за <= 15 с до конца
            uint64_t totalDurMs = audio_get_duration_ms();
            if (totalDurMs == 0) {
                totalDurMs = m_currentTrack.durationMs;
            }
            if (!m_nextTrackPrefetched && totalDurMs > 18000 && rustPosMs > 0 && totalDurMs > rustPosMs) {
                uint64_t remainingMs = totalDurMs - rustPosMs;
                if (remainingMs <= 15000) {
                    m_nextTrackPrefetched = true;
                    int nextQIdx = computeNextQueueIndex();
                    if (nextQIdx >= 0) {
                        prefetchTrackInQueue(nextQIdx);
                    }
                }
            }
        }
    }

    m_lastRustState = rustState;
}

int MainWindow::computeNextQueueIndex() {
    int count = m_playQueue.size();
    if (count == 0) return -1;

    int curIdx = m_playQueueIndex;
    if (curIdx < 0 || curIdx >= count) curIdx = 0;

    if (m_settings.repeatMode == 2) {
        return curIdx;
    }

    if (m_playingWave) return curIdx + 1 < count ? curIdx + 1 : -1;
    if (m_settings.shuffleEnabled && count > 1) {
        if (m_plannedShuffleNextIndex >= 0 && m_plannedShuffleNextIndex < count && m_plannedShuffleNextIndex != curIdx) {
            return m_plannedShuffleNextIndex;
        }
        int candidate = QRandomGenerator::global()->bounded(count);
        if (candidate == curIdx) {
            candidate = (curIdx + 1) % count;
        }
        m_plannedShuffleNextIndex = candidate;
        return candidate;
    }

    int nextIdx = curIdx + 1;
    if (nextIdx >= count) {
        if (m_settings.repeatMode == 1) {
            return 0;
        }
        return -1;
    }
    return nextIdx;
}

void MainWindow::onTrackFinishedAutoAdvance() {
    if (m_playQueue.isEmpty()) {
        setPlaybackStatusText(MainWindow::tr("Ожидание"));
        return;
    }

    int nextIdx = computeNextQueueIndex();
    m_plannedShuffleNextIndex = -1;

    if (nextIdx < 0) {
        if (m_playingWave) {
            m_waitingForWave = true;
            setPlaybackStatusText(MainWindow::tr("Загружаем продолжение Моей волны…"));
            requestWave(m_waveSource, false);
            return;
        }
        m_isPaused = false;
        m_hasStartedPlaying = false;
        setPlaybackStatusText(MainWindow::tr("Завершено"));
        syncPlayPauseButtons(false);
        updateActiveTrackVisuals();
        return;
    }

    playTrackFromQueue(nextIdx);
}

// ==================== НАВИГАЦИЯ ПО РАЗДЕЛАМ И «МОЕЙ ВОЛНЕ» ====================

void MainWindow::onSelectServiceTab(const QString& service) {
    closeEmbeddedSettingsIfOpen();
    if (m_centerStack->currentIndex() == 0 && service != m_activeService) animatePageTransition();
    m_activeService = service;
    m_settings.lastActiveTab = service;
    m_isMergedLibrary = false;

    m_mergeLibraryBtn->blockSignals(true);
    m_mergeLibraryBtn->setChecked(false);
    m_mergeLibraryBtn->blockSignals(false);

    m_tabYandexBtn->setChecked(service == "Yandex");
    m_tabSpotifyBtn->setChecked(service == "Spotify");
    m_tabLocalBtn->setChecked(service == "Local");
    if (m_tabPlaylistsBtn) m_tabPlaylistsBtn->setChecked(false);
    syncNavigationHighlight();

    QString defaultPl = (service == "Local") ? "all_local" : "liked";
    loadServiceData(service, defaultPl);
}

void MainWindow::onShowHome() {
    if (!m_homePage) return;
    m_searchDebounceTimer->stop();
    ++m_viewRequestId;
    closeEmbeddedSettingsIfOpen();
    m_showingWave = false;
    m_isRemoteSearchActive = false;
    m_activeService = "Home";
    m_activePlaylistId = "home";
    m_searchEdit->clear();
    m_catalogHistory.clear();
    m_settings.lastActiveTab = "Home";
    m_isMergedLibrary = false;
    for (auto* button : {m_mergeLibraryBtn, m_tabYandexBtn, m_tabSpotifyBtn, m_tabLocalBtn, m_tabPlaylistsBtn}) {
        const QSignalBlocker blocker(button);
        button->setChecked(false);
    }
    syncNavigationHighlight();
    m_playlistHeaderActions->hide();
    m_trackListHeaderLabel->clear();
    m_homePage->setNickname(m_settings.userNickname);
    m_centerStack->setCurrentWidget(m_homePage);
}

void MainWindow::onShowWave() {
    if (m_showingWave && m_centerStack->currentIndex() == 0) return;
    if (m_centerStack->currentIndex() == 0) animatePageTransition();
    m_searchDebounceTimer->stop();
    ++m_viewRequestId;
    closeEmbeddedSettingsIfOpen();
    m_activeService = "Wave";
    m_activePlaylistId = "wave";
    m_isMergedLibrary = false;
    for (auto* button : {m_mergeLibraryBtn, m_tabYandexBtn, m_tabSpotifyBtn, m_tabLocalBtn, m_tabPlaylistsBtn}) {
        const QSignalBlocker blocker(button);
        button->setChecked(false);
    }
    syncNavigationHighlight();
    renderWave();
}

void MainWindow::renderWave() {
    populateTrackList(m_waveTracks, MainWindow::tr("Моя волна"));
    m_showingWave = true;
    if (m_waveTracks.isEmpty()) {
        m_emptyStateWidget->hide();
        m_catalogMessage->setText(m_loadingWave ? MainWindow::tr("Подбираем Мою волну…")
                                               : MainWindow::tr("Активной волны пока нет. Нажмите «Новая волна»."));
        m_catalogMessage->show();
        m_catalogSpace->show();
    }
}

void MainWindow::onTriggerWaveStream(const QString& source) {
    onShowWave();
    requestWave(source, true);
}

void MainWindow::requestWave(const QString& source, bool restart) {
    if (m_loadingWave) {
        if (restart) m_pendingWaveSource = source;
        return;
    }
    m_loadingWave = true;
    if (m_showingWave && m_centerStack->currentIndex() == 0 && m_waveTracks.isEmpty()) renderWave();
    const auto playRequest = m_playRequestId.load();
    std::thread([this, source, restart, playRequest] {
        QList<TrackItemData> tracks;
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                tracks = parsePyTrackList(m_pyServiceManager.attr("get_my_wave_recommendations")(
                    source.toStdString(), restart));
            }
        } catch (const std::exception&) {
            qWarning("Не удалось загрузить рекомендации Моей волны");
        }

        QMetaObject::invokeMethod(this, [this, source, restart, playRequest, tracks] {
            m_loadingWave = false;
            if (const auto pending = std::exchange(m_pendingWaveSource, {}); !pending.isEmpty()) {
                requestWave(pending, true);
                return;
            }
            if ((restart && playRequest != m_playRequestId.load()) || (!restart && !m_playingWave)) {
                if (m_showingWave && m_centerStack->currentIndex() == 0 && m_waveTracks.isEmpty()) renderWave();
                return;
            }
            QList<TrackItemData> additions;
            for (const auto& track : tracks) {
                const auto matches = [&track](const TrackItemData& other) { return track.matches(other); };
                if ((!restart && std::any_of(m_playQueue.cbegin(), m_playQueue.cend(), matches)) ||
                    std::any_of(additions.cbegin(), additions.cend(), matches)) continue;
                additions.append(track);
            }
            const bool showing = m_showingWave && m_centerStack->currentIndex() == 0;
            if (additions.isEmpty()) {
                if (showing && m_waveTracks.isEmpty()) renderWave();
                const bool wasWaiting = std::exchange(m_waitingForWave, false);
                if (restart || wasWaiting) {
                    showStatusToast(MainWindow::tr("Не удалось загрузить рекомендации для Моей волны"));
                    if (wasWaiting) setPlaybackStatusText(MainWindow::tr("Завершено"));
                }
                return;
            }
            if (restart) {
                m_waveSource = source;
                m_playQueue = additions;
                m_waveTracks = additions;
                m_playingWave = true;
                m_waitingForWave = false;
                m_prefetchedQueueIndex = -1;
                if (showing) renderWave();
                playTrackFromQueue(0);
                return;
            }

            const auto firstNewTrack = m_playQueue.size();
            m_playQueue.append(additions);
            m_waveTracks = m_playQueue;
            if (showing) {
                auto* bar = m_trackListWidget->verticalScrollBar();
                const auto scroll = bar->value();
                const QSignalBlocker blockScroll(bar);
                m_displayedTracks.append(additions);
                m_allLoadedTracks.append(additions);
                appendNextTrackPage(70, false);
                bar->setValue(scroll);
            } else {
                const auto view = m_viewRequestId.load();
                for (const auto& item : additions.mid(0, 5))
                    loadCatalogImage(item.coverUrl, view, [](const QPixmap&) {});
            }
            if (std::exchange(m_waitingForWave, false)) playTrackFromQueue(firstNewTrack);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onToggleMergeLibrary(bool merged) {
    m_isMergedLibrary = merged;

    if (merged) {
        m_tabYandexBtn->setChecked(false);
        m_tabSpotifyBtn->setChecked(false);
        m_tabLocalBtn->setChecked(false);
        if (m_tabPlaylistsBtn) m_tabPlaylistsBtn->setChecked(false);
        syncNavigationHighlight();
        if (m_centerStack->currentIndex() == 0) animatePageTransition();
        loadServiceData("Merged", "merged_all");
    } else {
        onSelectServiceTab(m_activeService);
    }
}

void MainWindow::onToggleDeckShuffle(bool checked) {
    m_settings.shuffleEnabled = checked;
    m_plannedShuffleNextIndex = -1;
    m_nextTrackPrefetched = false;
    if (m_deckShuffleBtn && m_deckShuffleBtn->isChecked() != checked) {
        m_deckShuffleBtn->blockSignals(true);
        m_deckShuffleBtn->setChecked(checked);
        m_deckShuffleBtn->blockSignals(false);
    }
    if (checked) {
        onSmartShuffleClicked();
    } else {
        showStatusToast(tr("Перемешивание выключено"));
    }
}

void MainWindow::onCycleRepeatMode() {
    m_settings.repeatMode = (m_settings.repeatMode + 1) % 3;
    m_plannedShuffleNextIndex = -1;
    m_nextTrackPrefetched = false;
    updateRepeatButtonVisual();
    if (m_settings.repeatMode == 0) {
        showStatusToast(tr("Повтор: Выключен"));
    } else if (m_settings.repeatMode == 1) {
        showStatusToast(tr("Повтор: Весь плейлист"));
    } else {
        showStatusToast(tr("Повтор: Текущий трек"));
    }
}

void MainWindow::updateRepeatButtonVisual() {
    if (!m_repeatBtn) return;
    if (m_settings.repeatMode == 0) {
        m_repeatBtn->setIcon(paletteIcon("assets/icons/repeat.svg", m_effectiveTextColor));
        m_repeatBtn->setChecked(false);
        m_repeatBtn->setToolTip(tr("Повтор: Выкл (нажмите для повтора плейлиста)"));
    } else if (m_settings.repeatMode == 1) {
        m_repeatBtn->setIcon(paletteIcon("assets/icons/repeat.svg", m_effectiveTextColor));
        m_repeatBtn->setChecked(true);
        m_repeatBtn->setToolTip(tr("Повтор: Весь плейлист (нажмите для повтора одного трека)"));
    } else {
        m_repeatBtn->setIcon(paletteIcon("assets/icons/repeat_one.svg", m_effectiveTextColor));
        m_repeatBtn->setChecked(true);
        m_repeatBtn->setToolTip(tr("Повтор: Один трек (нажмите чтобы выключить)"));
    }
}

void MainWindow::onToggleDebugConsole() {
    if (!m_debugConsolePanel) return;
    const bool nextVis = !m_consoleVisible;
    m_consoleVisible = nextVis;
    if (m_consoleToggleBtn) m_consoleToggleBtn->setChecked(nextVis);
    if (nextVis) {
        pollPythonDebugLogs();
        int panelW = qBound(340, width() - 90, 580);
        int panelH = qBound(150, height() - 180, 240);
        m_debugConsolePanel->setFixedSize(panelW, panelH);
        int x = width() - m_debugConsolePanel->width() - 66;
        int y = height() - m_debugConsolePanel->height() - 134;
        m_debugConsolePanel->move(qMax(16, x), qMax(64, y));
        m_debugConsolePanel->raise();
    }
    UiMotion::setFadedVisible(m_debugConsolePanel, nextVis);
}

void MainWindow::appendDebugLog(const QString& line) {
    if (!m_debugLogView) return;
    m_debugLogView->appendPlainText(line);
}

void MainWindow::pollPythonDebugLogs() {
    if (!m_debugLogView) return;
    QStringList newLines;
    try {
        py::gil_scoped_acquire acquire;
        if (!m_pyServiceManager) return;
        py::list logs = m_pyServiceManager.attr("drain_logs")();
        for (auto item : logs) {
            newLines.append(QString::fromStdString(py::str(item).cast<std::string>()));
        }
    } catch (...) {}

    for (const QString& l : newLines) {
        m_debugLogView->appendPlainText(l);
    }
}

void MainWindow::onSmartShuffleClicked() {
    QList<TrackItemData> currentTracks;
    for (int i = 0; i < m_trackListWidget->count(); ++i) {
        if (auto* w = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(m_trackListWidget->item(i)))) {
            currentTracks.append(w->trackData());
        }
    }

    const uint64_t viewReqId = ++m_viewRequestId;

    std::thread([this, currentTracks, viewReqId]() {
        QList<TrackItemData> parsed;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list inList;
            for (const auto& t : currentTracks) {
                inList.append(trackDataToPyDict(t));
            }
            py::list shuffled = inList.empty()
                ? m_pyServiceManager.attr("get_merged_tracks")(true)
                : m_pyServiceManager.attr("smart_shuffle_tracks")(inList);
            parsed = parsePyTrackList(shuffled);
        } catch (const std::exception& e) {
            qWarning("Ошибка в Smart Shuffle: %s", e.what());
            return;
        }

        QMetaObject::invokeMethod(this, [this, parsed, viewReqId]() {
            if (viewReqId != m_viewRequestId.load()) return;
            populateTrackList(parsed, "Умное перемешивание (Shuffle)");
            showStatusToast(tr("Очередь перемешана без повторов исполнителей подряд"));
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::refreshSidebarPlaylistsAsync() {
    struct PlEntry { QString id; QString title; QString service; int count; };
    QString targetSrv = m_isMergedLibrary ? "Merged" : m_activeService;
    const uint64_t plReqId = ++m_playlistRequestId;

    std::thread([this, targetSrv, plReqId]() {
        QList<PlEntry> entries;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list playlists = m_pyServiceManager.attr("get_service_playlists")(targetSrv.toStdString());
            for (auto item : playlists) {
                py::dict d = py::cast<py::dict>(item);
                entries.append({
                    QString::fromStdString(py::str(d["id"]).cast<std::string>()),
                    QString::fromStdString(py::str(d["title"]).cast<std::string>()),
                    QString::fromStdString(py::str(d["service"]).cast<std::string>()),
                    d.contains("count") ? d["count"].cast<int>() : -1
                });
            }
        } catch (const std::exception& e) {
            qWarning("Ошибка обновления плейлистов: %s", e.what());
            return;
        }

        QMetaObject::invokeMethod(this, [this, entries, plReqId]() {
            if (plReqId != m_playlistRequestId.load()) return;
            QStringList titles;
            for (const auto& e : entries) {
                auto title = e.title;
                if (e.id == "liked" && e.service == "Yandex") title = MainWindow::tr("Мне нравится");
                else if (e.id == "liked" && e.service == "Spotify") title = MainWindow::tr("Любимые треки");
                else if (e.id == "merged_liked" && e.service == "Merged") title = MainWindow::tr("Все любимые треки");
                else if (e.id == "merged_all" && e.service == "Merged") title = MainWindow::tr("Вся объединённая медиатека");
                else if (e.id == "all_local" && e.service == "Local") title = MainWindow::tr("Все локальные аудиофайлы");
                if (e.count >= 0) title += QString(" (%1)").arg(e.count);
                titles.append(title);
            }
            bool unchanged = entries.size() == m_playlistWidget->count();
            for (int i = 0; unchanged && i < entries.size(); ++i) {
                const auto* item = m_playlistWidget->item(i);
                unchanged = item->text() == titles.at(i) && item->data(Qt::UserRole) == entries.at(i).id &&
                            item->data(Qt::UserRole + 1) == entries.at(i).service;
            }
            if (unchanged) return;
            m_playlistWidget->setUpdatesEnabled(false);
            m_playlistWidget->clear();
            for (int i = 0; i < entries.size(); ++i) {
                const auto& e = entries.at(i);
                const auto& title = titles.at(i);
                auto* plItem = new QListWidgetItem(title);
                plItem->setToolTip(title);
                plItem->setData(Qt::UserRole, e.id);
                plItem->setData(Qt::UserRole + 1, e.service);
                m_playlistWidget->addItem(plItem);
            }
            m_playlistWidget->setUpdatesEnabled(true);
            UiMotion::fadeIn(m_playlistWidget->viewport(), 135, 0.72);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::loadServiceData(const QString& service, const QString& playlistId, bool forceRefresh) {
    if (service == "Home") {
        onShowHome();
        return;
    }
    if (service == "Wave") {
        onShowWave();
        return;
    }
    m_showingWave = false;
    if ((m_activeService == "Home" || m_activeService == "Wave") && service != "Merged") {
        m_activeService = service;
    }
    m_searchDebounceTimer->stop();
    const uint64_t viewReqId = ++m_viewRequestId;
    m_activePlaylistId = playlistId;
    refreshSidebarPlaylistsAsync();

    QString cacheKey = QString("%1::%2").arg(service, playlistId);
    if (!forceRefresh && m_tabTrackCache.contains(cacheKey)) {
        const QList<TrackItemData>& cachedList = m_tabTrackCache[cacheKey];
        QString sectionTitle = (service == "Yandex") ? MainWindow::tr("Яндекс Музыка")
            : (service == "Spotify" ? "Spotify"
            : (service == "Merged" ? MainWindow::tr("Объединённая медиатека") : MainWindow::tr("Локальные файлы")));
        populateTrackList(cachedList, QString("%1 (%2)").arg(sectionTitle).arg(cachedList.size()), playlistId != "liked");
        return;
    }

    QString yandexToken = m_settings.yandexToken;
    QString spId = m_settings.spotifyClientId;
    QString spSec = m_settings.spotifyClientSecret;

    std::thread([this, service, playlistId, cacheKey, yandexToken, spId, spSec, viewReqId]() {
        QList<TrackItemData> parsed;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list tracks;
            if (service == "Merged") {
                tracks = m_pyServiceManager.attr("get_merged_tracks")(false);
            } else if (service == "Yandex") {
                tracks = m_pyServiceManager.attr("fetch_yandex_tracks")(
                    yandexToken.toStdString(), playlistId.toStdString()
                );
            } else if (service == "Spotify") {
                tracks = m_pyServiceManager.attr("fetch_spotify_tracks")(
                    spId.toStdString(),
                    spSec.toStdString(),
                    playlistId.toStdString()
                );
            } else {
                tracks = m_pyServiceManager.attr("scan_local_directory")(
                    playlistId == "all_local" ? "" : playlistId.toStdString()
                );
            }
            parsed = parsePyTrackList(tracks);
        } catch (const std::exception& e) {
            qWarning("Ошибка при загрузке медиатеки: %s", e.what());
            return;
        }

        QMetaObject::invokeMethod(this, [this, service, playlistId, cacheKey, parsed, viewReqId]() {
            if (viewReqId != m_viewRequestId.load()) return;
            if (!parsed.isEmpty()) {
                m_tabTrackCache[cacheKey] = parsed;
            }
            QString sectionTitle = (service == "Yandex") ? MainWindow::tr("Яндекс Музыка")
                : (service == "Spotify" ? "Spotify"
                : (service == "Merged" ? MainWindow::tr("Объединённая медиатека") : MainWindow::tr("Локальные файлы")));
            populateTrackList(parsed, QString("%1 (%2)").arg(sectionTitle).arg(parsed.size()), playlistId != "liked");
            if (!parsed.isEmpty() && m_centerStack->currentIndex() == 0) animatePageTransition();
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onPlaylistClicked(QListWidgetItem* item) {
    if (!item) return;
    closeEmbeddedSettingsIfOpen();
    QString playlistId = item->data(Qt::UserRole).toString();
    QString srv = item->data(Qt::UserRole + 1).toString();
    QMetaObject::invokeMethod(this, [this, srv, playlistId]() {
        if (m_centerStack->currentIndex() == 0) animatePageTransition();
        loadServiceData(srv, playlistId);
    }, Qt::QueuedConnection);
}

// ==================== ГЛОБАЛЬНЫЙ ПОИСК В ФОНОВОМ ПОТОКЕ ====================

void MainWindow::onSearchTextEdited(const QString& query) {
    ++m_viewRequestId;
    m_searchDebounceTimer->stop();
    if (query.trimmed().isEmpty()) {
        loadServiceData(m_isMergedLibrary ? "Merged" : m_activeService, m_activePlaylistId);
    } else {
        m_searchDebounceTimer->start();
    }
}

namespace {
QVariantMap catalogItemFromPy(const py::dict& item) {
    QVariantMap fields;
    for (const auto* key : {"id", "source", "kind", "title", "subtitle", "cover_url", "owner", "bio"}) {
        if (item.contains(key)) {
            fields.insert(QString::fromLatin1(key), QString::fromStdString(py::str(item[key]).cast<std::string>()));
        }
    }
    return fields;
}

QVariantList catalogItemsFromPy(const py::list& items) {
    QVariantList fields;
    for (const auto& item : items) fields.append(catalogItemFromPy(py::cast<py::dict>(item)));
    return fields;
}
}

void MainWindow::onTriggerGlobalSearch() {
    m_searchDebounceTimer->stop();
    const auto query = m_searchEdit->text().trimmed();
    const bool browsingEntity = !m_catalogHistory.isEmpty();
    m_catalogHistory.clear();
    if (query.isEmpty()) {
        loadServiceData(m_isMergedLibrary ? "Merged" : m_activeService, m_activePlaylistId);
        return;
    }
    closeEmbeddedSettingsIfOpen();

    const auto kind = m_catalogKind;
    const auto scope = m_searchScopeCombo->currentData().toString();
    const QStringList requestKey{query, scope, kind};
    if (!browsingEntity && m_lastSearchView == m_viewRequestId.load() && m_lastSearchKey == requestKey) return;
    const bool directPlaylist = kind == "track" &&
        (query.contains("spotify.com/playlist/", Qt::CaseInsensitive) ||
         query.contains("spotify:playlist:", Qt::CaseInsensitive));
    if (m_centerStack->currentIndex() == 0) animatePageTransition();
    const auto title = QString(MainWindow::tr("Поиск «%1»")).arg(query);
    populateTrackList({}, title);
    m_isRemoteSearchActive = true;
    m_emptyStateWidget->hide();
    m_catalogBar->show();
    m_catalogBack->hide();
    for (auto* category : m_catalogCategories->buttons()) category->show();
    m_catalogMessage->setText(MainWindow::tr("Ищем…"));
    m_catalogMessage->show();
    m_catalogSpace->show();

    const auto viewReqId = ++m_viewRequestId;
    m_lastSearchView = viewReqId;
    m_lastSearchKey = requestKey;
    std::thread([this, query, scope, kind, directPlaylist, title, viewReqId]() {
        QList<TrackItemData> tracks;
        QVariantList entities;
        QString message;
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                if (kind == "track") {
                    tracks = parsePyTrackList(m_pyServiceManager.attr("global_search")(
                        query.toStdString(), scope.toStdString()));
                    if (tracks.isEmpty() && (scope == "All" || scope == "Spotify") &&
                        m_pyServiceManager.attr("spotify_catalog_client")().is_none()) {
                        message = "Для полного поиска Spotify подключите Spotify Web API через «Синхронизировать». "
                                  "Можно также открыть публичную ссылку Spotify.";
                    }
                } else {
                    const py::dict results = m_pyServiceManager.attr("search_catalog")(
                        query.toStdString(), scope.toStdString(), kind.toStdString());
                    entities = catalogItemsFromPy(results["items"]);
                    message = QString::fromStdString(results["message"].cast<std::string>());
                }
            }
        } catch (const std::exception&) {
            message = MainWindow::tr("Не удалось загрузить результаты поиска");
        }

        QMetaObject::invokeMethod(this, [this, tracks, entities, directPlaylist, title, message, viewReqId]() {
            if (viewReqId != m_viewRequestId.load()) return;
            if (directPlaylist && !tracks.isEmpty()) refreshSidebarPlaylistsAsync();
            populateTrackList(tracks, title, directPlaylist, true);
            m_isRemoteSearchActive = true;
            m_emptyStateWidget->hide();
            m_catalogBar->show();
            m_catalogBack->hide();
            for (auto* category : m_catalogCategories->buttons()) category->show();
            if (tracks.isEmpty() && entities.isEmpty()) m_lastSearchKey.clear();
            showCatalogItems(entities);
            const auto hint = tracks.isEmpty() && entities.isEmpty() && message.isEmpty()
                ? QString(MainWindow::tr("Ничего не найдено")) : message;
            m_catalogMessage->setText(hint);
            m_catalogMessage->setVisible(!hint.isEmpty());
            m_catalogSpace->setVisible(tracks.isEmpty() && entities.isEmpty());
            if ((!tracks.isEmpty() || !entities.isEmpty()) && m_centerStack->currentIndex() == 0) animatePageTransition();
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::showCatalogItems(const QVariantList& items, bool compact) {
    UiMotion::stop(m_catalogItems, "releaseListHeight");
    bool sameItems = m_catalogItems->count() == items.size();
    for (int i = 0; sameItems && i < items.size(); ++i) {
        sameItems = m_catalogItems->item(i)->data(Qt::UserRole).toMap() == items.at(i).toMap();
    }
    const bool cards = !items.isEmpty() && items.first().toMap().value("kind").toString() != "artist";
    m_catalogItems->setViewMode(cards ? QListView::IconMode : QListView::ListMode);
    m_catalogItems->setFlow(cards ? QListView::LeftToRight : QListView::TopToBottom);
    m_catalogItems->setWrapping(cards && !compact);
    m_catalogItems->setGridSize(cards ? QSize(148, 132) : QSize());
    m_catalogItems->setMovement(QListView::Static);
    m_catalogItems->setResizeMode(QListView::Adjust);
    m_catalogItems->setIconSize(cards ? QSize(72, 72) : QSize(36, 36));
    m_catalogItems->setVerticalScrollBarPolicy(compact ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    m_catalogItems->setHorizontalScrollBarPolicy(compact ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    m_catalogItems->setMaximumHeight(compact ? 146 : QWIDGETSIZE_MAX);
    m_catalogItems->setMinimumHeight(compact && !items.isEmpty() ? 146 : 0);
    m_catalogItems->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_catalogItems->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_catalogItems->setVisible(!items.isEmpty());
    if (sameItems) return;
    m_catalogItems->clear();
    const auto requestId = m_viewRequestId.load();
    for (const auto& entry : items) {
        const auto fields = entry.toMap();
        const auto name = fields.value("title").toString();
        const auto provider = fields.value("source").toString() == "Yandex" ? QString(MainWindow::tr("Яндекс Музыка")) : QString("Spotify");
        const auto subtitle = fields.value("subtitle").toString();
        const auto details = subtitle.isEmpty() ? provider : subtitle + " · " + provider;
        auto* item = new QListWidgetItem(m_catalogItems);
        const QFontMetrics metrics(m_catalogItems->font());
        item->setText(cards ? metrics.elidedText(name, Qt::ElideRight, 130) + "\n" +
            metrics.elidedText(details, Qt::ElideRight, 130) : name + "\n" + details);
        item->setToolTip(name + " · " + details);
        item->setSizeHint(cards ? QSize(148, 132) : QSize(0, 48));
        if (cards) {
            item->setIcon(paletteIcon("assets/icons/playlists.svg", m_effectiveTextColor));
            item->setData(Qt::UserRole + 1, true);
        }
        item->setData(Qt::UserRole, fields);
        const QPersistentModelIndex index = m_catalogItems->indexFromItem(item);
        loadCatalogImage(fields.value("cover_url").toString(), requestId, [this, index](const QPixmap& image) {
            if (!index.isValid()) return;
            auto* model = m_catalogItems->model();
            const auto icon = QIcon(image);
            const auto bounds = m_catalogItems->visualRect(index);
            const auto size = m_catalogItems->iconSize();
            const auto previous = qvariant_cast<QIcon>(index.data(Qt::DecorationRole)).pixmap(size);
            model->setData(index, false, Qt::UserRole + 1);
            if (m_reduceMotion || !m_catalogItems->isVisible() ||
                !m_catalogItems->viewport()->rect().intersects(bounds)) {
                model->setData(index, icon, Qt::DecorationRole);
                return;
            }
            const auto next = icon.pixmap(size);
            UiMotion::animate(m_catalogItems, QString("catalogIcon/%1").arg(index.row()), 0.0, 1.0, 145,
                [index, model, previous, next](const QVariant& value) {
                    if (index.isValid()) model->setData(index, UiMotion::blendIcon(previous, next, value.toReal()),
                                                       Qt::DecorationRole);
                },
                [index, model, icon] { if (index.isValid()) model->setData(index, icon, Qt::DecorationRole); });
        });
    }
}

void MainWindow::openCatalogEntity(const QVariantMap& entity) {
    if (entity.value("id").toString().isEmpty()) return;
    // Keep on-screen rows while a duplicate click or activation targets the same entity.
    const QVariantMap selection = entity;
    const QStringList key{selection.value("source").toString(), selection.value("kind").toString(),
                          selection.value("id").toString(), selection.value("owner").toString()};
    if (key == m_catalogEntityKey && m_catalogEntityView == m_viewRequestId.load()) return;
    m_searchDebounceTimer->stop();
    m_catalogEntityKey = key;
    if (m_catalogHistory.isEmpty() || m_catalogHistory.last() != selection) m_catalogHistory.append(selection);
    if (m_centerStack->currentIndex() == 0) animatePageTransition();
    const auto title = selection.value("title").toString();
    populateTrackList({}, title);
    m_isRemoteSearchActive = true;
    m_emptyStateWidget->hide();
    m_catalogBar->show();
    m_catalogBack->show();
    for (auto* category : m_catalogCategories->buttons()) category->hide();
    m_catalogMessage->setText(MainWindow::tr("Загружаем…"));
    m_catalogMessage->show();
    m_catalogSpace->show();

    const auto viewReqId = ++m_viewRequestId;
    m_catalogEntityView = viewReqId;
    std::thread([this, selection, viewReqId]() {
        QVariantMap profile = selection;
        QVariantList albums;
        QList<TrackItemData> tracks;
        QString message;
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                py::dict request;
                for (auto it = selection.cbegin(); it != selection.cend(); ++it) {
                    request[py::str(it.key().toStdString())] = it->toString().toStdString();
                }
                const py::dict result = m_pyServiceManager.attr("open_catalog_entity")(request);
                profile = catalogItemFromPy(result["entity"]);
                albums = catalogItemsFromPy(result["albums"]);
                tracks = parsePyTrackList(result["tracks"]);
                if (selection.value("kind").toString() == "artist") {
                    QSet<QString> seen;
                    tracks.removeIf([&seen](const TrackItemData& track) {
                        if (track.trackId.isEmpty()) return false;
                        if (seen.contains(track.trackId)) return true;
                        seen.insert(track.trackId);
                        return false;
                    });
                }
                message = QString::fromStdString(result["message"].cast<std::string>());
            }
        } catch (const std::exception&) {
            message = MainWindow::tr("Не удалось загрузить страницу");
        }
        QMetaObject::invokeMethod(this, [this, profile, albums, tracks, message, viewReqId]() {
            if (viewReqId != m_viewRequestId.load()) return;
            const auto name = profile.value("title").toString();
            const auto kind = profile.value("kind").toString();
            const bool artist = kind == "artist";
            populateTrackList(tracks, artist ? QString(MainWindow::tr("Исполнитель")) : name, false, true, artist);
            m_artistTrackToggle->setVisible(artist && tracks.size() > 6);
            m_artistTrackToggle->setText(MainWindow::tr("Все треки"));
            m_isRemoteSearchActive = true;
            m_emptyStateWidget->hide();
            m_catalogBar->show();
            m_catalogBack->show();
            for (auto* category : m_catalogCategories->buttons()) category->hide();
            m_catalogName->setText(name);
            const auto bio = artist ? profile.value("bio").toString().simplified() : QString();
            m_catalogBio->setVisible(!bio.isEmpty());
            m_catalogBio->setProperty("description", bio);
            m_catalogBio->setText(m_catalogBio->fontMetrics().elidedText(bio, Qt::ElideRight,
                                                                        qBound(120, width() / 4, 420)));
            if (!bio.isEmpty()) m_catalogBio->setAccessibleName(MainWindow::tr("Биография исполнителя"));
            if (tracks.isEmpty() && albums.isEmpty() && !message.isEmpty()) m_catalogEntityKey.clear();
            m_catalogAvatar->setPixmap({});
            m_catalogAvatar->setText("♪");
            m_catalogProfile->show();
            const auto hint = tracks.isEmpty() && albums.isEmpty() && message.isEmpty()
                ? QString(MainWindow::tr("Нет доступных треков")) : message;
            m_catalogMessage->setText(hint);
            m_catalogMessage->setVisible(!hint.isEmpty());
            if (artist) {
                m_artistAlbums = albums;
                m_artistAlbumToggle->setVisible(!albums.isEmpty());
                m_artistAlbumToggle->setText(MainWindow::tr("Все релизы"));
            }
            showCatalogItems(albums, artist);
            m_catalogSpace->setVisible(artist || (tracks.isEmpty() && albums.isEmpty()));
            if (m_centerStack->currentIndex() == 0) animatePageTransition();
            loadCatalogImage(profile.value("cover_url").toString(), viewReqId, [this](const QPixmap& source) {
                QPixmap rounded(52, 52);
                rounded.fill(Qt::transparent);
                QPainter painter(&rounded);
                painter.setRenderHint(QPainter::Antialiasing);
                QPainterPath clip;
                clip.addRoundedRect(0, 0, 52, 52, 9, 9);
                painter.setClipPath(clip);
                const auto scaled = source.scaled(52, 52, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                painter.drawPixmap((52 - scaled.width()) / 2, (52 - scaled.height()) / 2, scaled);
                m_catalogAvatar->setPixmap(rounded);
                UiMotion::fadeIn(m_catalogAvatar);
            });
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::loadCatalogImage(const QString& url, std::optional<uint64_t> requestId,
                                  const std::function<void(const QPixmap&)>& apply) {
    const auto imageUrl = CoverImage::remoteUrl(url);
    if (imageUrl.isEmpty()) return;
    const auto cacheKey = imageUrl.toString();
    QPixmap cached;
    if (QPixmapCache::find(cacheKey, &cached)) {
        apply(cached);
        return;
    }
    auto& requests = m_catalogImageRequests[cacheKey];
    requests.append([this, requestId, apply](const QPixmap& image) {
        if (!requestId || m_viewRequestId.load() == *requestId) apply(image);
    });
    if (requests.size() == 1) fetchCatalogImage(imageUrl, true);
}

void MainWindow::fetchCatalogImage(const QUrl& imageUrl, bool allowRetry) {
    const auto cacheKey = imageUrl.toString();
    QNetworkRequest request(imageUrl);
    request.setTransferTimeout(8000);
    // Retry stalled image streams on a fresh HTTP/1.1 connection.
    if (!allowRetry) request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    auto* reply = m_catalogCoverNam->get(request);
    CoverImage::limitDownload(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, imageUrl, cacheKey, allowRetry] {
        reply->deleteLater();
        const auto error = reply->error();
        if (error != QNetworkReply::NoError) {
            const bool temporary = error == QNetworkReply::RemoteHostClosedError ||
                error == QNetworkReply::TemporaryNetworkFailureError || error == QNetworkReply::TimeoutError ||
                error == QNetworkReply::ServiceUnavailableError;
            if (allowRetry && temporary) {
                QTimer::singleShot(350, this, [this, imageUrl] { fetchCatalogImage(imageUrl, false); });
                return;
            }
            m_catalogImageRequests.remove(cacheKey);
            appendDebugLog(tr("[Обложки] Ошибка загрузки (%1).").arg(int(error)));
            return;
        }
        CoverImage::decode(reply->readAll(), this, [this, cacheKey](const QImage& decoded) {
            const auto callbacks = m_catalogImageRequests.take(cacheKey);
            if (decoded.isNull()) {
                appendDebugLog(tr("[Обложки] Сервер вернул нечитаемое изображение."));
                return;
            }
            const auto image = QPixmap::fromImage(decoded);
            QPixmapCache::insert(cacheKey, image);
            for (const auto& callback : callbacks) callback(image);
        });
    });
}

// ==================== АСИНХРОННОЕ УПРАВЛЕНИЕ ЛАЙКАМИ (♥) И ПЛЕЙЛИСТАМИ (+) ====================

void MainWindow::onTrackLikeRequested(const TrackItemData& track, const QString& targetService) {
    std::thread([this, track, targetService]() {
        bool likedYm = track.likedYm;
        bool likedSp = track.likedSp;
        QString msg = "Статус «Мне нравится» обновлён";

        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::dict res = m_pyServiceManager.attr("toggle_like")(
                trackDataToPyDict(track), targetService.toStdString()
            );
            if (res.contains("liked_ym")) likedYm = res["liked_ym"].cast<bool>();
            if (res.contains("liked_sp")) likedSp = res["liked_sp"].cast<bool>();
            if (res.contains("message")) msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
        } catch (const std::exception& e) {
            msg = QString("Ошибка лайка: %1").arg(e.what());
        }

        QMetaObject::invokeMethod(this, [this, track, likedYm, likedSp, msg]() {
            for (auto* tracks : {&m_allLoadedTracks, &m_displayedTracks, &m_playQueue}) {
                for (auto& entry : *tracks) {
                    if (entry.matches(track) || track.matches(entry)) {
                        entry.likedYm = likedYm;
                        entry.likedSp = likedSp;
                    }
                }
            }
            for (int i = 0; i < m_trackListWidget->count(); ++i) {
                if (auto* w = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(m_trackListWidget->item(i)))) {
                    if (w->trackData().matches(track) || track.matches(w->trackData())) {
                        w->setLikedState(likedYm, likedSp);
                    }
                }
            }
            if (m_hasCurrentTrack && (m_currentTrack.matches(track) || track.matches(m_currentTrack))) {
                m_currentTrack.likedYm = likedYm;
                m_currentTrack.likedSp = likedSp;
                if (likedYm && likedSp) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_both.svg"));
                else if (likedYm) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_ym.svg"));
                else if (likedSp) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_sp.svg"));
                else m_deckHeartBtn->setIcon(paletteIcon("assets/icons/heart_outline.svg", m_effectiveTextColor));
            }

            showStatusToast(msg);
            m_tabTrackCache.clear();
            refreshSidebarPlaylistsAsync();

            if (!m_isRemoteSearchActive && m_centerStack->currentIndex() == 0 &&
                (m_activePlaylistId == "liked" || m_isMergedLibrary)) {
                loadServiceData(m_isMergedLibrary ? "Merged" : m_activeService, m_activePlaylistId);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onHeartContextMenu(const TrackItemData& track, const QPoint& globalPos) {
    QMenu menu(this);

    QAction* actYm = menu.addAction(
        track.likedYm ? "Удалить из «Мне нравится» (Яндекс)" : tr("В «Мне нравится» (Яндекс)")
    );
    QAction* actSp = menu.addAction(
        track.likedSp ? "Удалить из «Любимые треки» (Spotify)" : tr("В «Любимые треки» (Spotify)")
    );
    menu.addSeparator();
    QAction* actBoth = menu.addAction(tr("Добавить сразу в оба сервиса"));

    QAction* chosen = menu.exec(globalPos);
    if (chosen == actYm) onTrackLikeRequested(track, "Yandex");
    else if (chosen == actSp) onTrackLikeRequested(track, "Spotify");
    else if (chosen == actBoth) onTrackLikeRequested(track, "Both");
}

void MainWindow::onAddToPlaylistMenu(const TrackItemData& track, const QPoint& globalPos) {
    std::thread([this, track, globalPos]() {
        QList<QPair<QString, QString>> ymPlaylists;
        QList<QPair<QString, QString>> spPlaylists;
        QString errStr;

        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::dict dual = m_pyServiceManager.attr("get_dual_playlists")();
            if (dual.contains("yandex")) {
                for (auto item : dual["yandex"]) {
                    py::dict d = py::cast<py::dict>(item);
                    ymPlaylists.append({
                        QString::fromStdString(py::str(d["id"]).cast<std::string>()),
                        QString::fromStdString(py::str(d["title"]).cast<std::string>())
                    });
                }
            }
            if (dual.contains("spotify")) {
                for (auto item : dual["spotify"]) {
                    py::dict d = py::cast<py::dict>(item);
                    spPlaylists.append({
                        QString::fromStdString(py::str(d["id"]).cast<std::string>()),
                        QString::fromStdString(py::str(d["title"]).cast<std::string>())
                    });
                }
            }
        } catch (const std::exception& e) {
            errStr = QString::fromStdString(e.what());
        }

        QMetaObject::invokeMethod(this, [this, track, globalPos, ymPlaylists, spPlaylists, errStr]() {
            if (!errStr.isEmpty()) {
                showStatusToast(tr("Ошибка чтения плейлистов: %1").arg(errStr));
                return;
            }

            QMenu menu(this);
            QAction* ymHeader = menu.addAction(tr("Плейлисты Яндекс Музыки"));
            ymHeader->setEnabled(false);

            for (const auto& pl : ymPlaylists) {
                QString plId = pl.first;
                QString plTitle = pl.second;
                QAction* act = menu.addAction("   " + plTitle);
                connect(act, &QAction::triggered, this, [this, track, plId]() {
                    std::thread([this, track, plId]() {
                        QString qmsg = "Добавлено в плейлист Яндекс Музыки";
                        try {
                            py::gil_scoped_acquire acquire;
                            std::string msg = m_pyServiceManager.attr("add_track_to_playlist")(
                                trackDataToPyDict(track), "Yandex", plId.toStdString()
                            ).cast<std::string>();
                            qmsg = QString::fromStdString(msg);
                        } catch (const std::exception& e) {
                            qmsg = QString("Ошибка: %1").arg(e.what());
                        }
                        QMetaObject::invokeMethod(this, [this, qmsg, plId]() {
                            showStatusToast(qmsg);
                            refreshSidebarPlaylistsAsync();
                            if (m_activePlaylistId == plId) loadServiceData("Yandex", plId);
                        }, Qt::QueuedConnection);
                    }).detach();
                });
            }

            QAction* actNewYm = menu.addAction(tr("   ＋ Новый плейлист (Яндекс)..."));
            connect(actNewYm, &QAction::triggered, this, [this, track]() {
                bool ok = false;
                QString name = ModalPanel::getText(
                    this, tr("Новый плейлист (Яндекс Музыка)"), tr("Название плейлиста:"), QLineEdit::Normal, "", &ok
                );
                if (ok && !name.trimmed().isEmpty()) {
                    std::thread([this, track, name]() {
                        QString qmsg;
                        try {
                            py::gil_scoped_acquire acquire;
                            std::string msg = m_pyServiceManager.attr("create_playlist_and_add")(
                                trackDataToPyDict(track), "Yandex", name.toStdString()
                            ).cast<std::string>();
                            qmsg = QString::fromStdString(msg);
                        } catch (const std::exception& e) {
                            qmsg = QString("Ошибка: %1").arg(e.what());
                        }
                        QMetaObject::invokeMethod(this, [this, qmsg]() {
                            showStatusToast(qmsg);
                            refreshSidebarPlaylistsAsync();
                        }, Qt::QueuedConnection);
                    }).detach();
                }
            });

            menu.addSeparator();

            QAction* spHeader = menu.addAction(tr("Плейлисты Spotify"));
            spHeader->setEnabled(false);

            for (const auto& pl : spPlaylists) {
                QString plId = pl.first;
                QString plTitle = pl.second;
                QAction* act = menu.addAction("   " + plTitle);
                connect(act, &QAction::triggered, this, [this, track, plId]() {
                    std::thread([this, track, plId]() {
                        QString qmsg = "Добавлено в плейлист Spotify";
                        try {
                            py::gil_scoped_acquire acquire;
                            std::string msg = m_pyServiceManager.attr("add_track_to_playlist")(
                                trackDataToPyDict(track), "Spotify", plId.toStdString()
                            ).cast<std::string>();
                            qmsg = QString::fromStdString(msg);
                        } catch (const std::exception& e) {
                            qmsg = QString("Ошибка: %1").arg(e.what());
                        }
                        QMetaObject::invokeMethod(this, [this, qmsg, plId]() {
                            showStatusToast(qmsg);
                            refreshSidebarPlaylistsAsync();
                            if (m_activePlaylistId == plId) loadServiceData("Spotify", plId);
                        }, Qt::QueuedConnection);
                    }).detach();
                });
            }

            QAction* actNewSp = menu.addAction(tr("   ＋ Новый плейлист (Spotify)..."));
            connect(actNewSp, &QAction::triggered, this, [this, track]() {
                bool ok = false;
                QString name = ModalPanel::getText(
                    this, tr("Новый плейлист (Spotify)"), tr("Название плейлиста:"), QLineEdit::Normal, "", &ok
                );
                if (ok && !name.trimmed().isEmpty()) {
                    std::thread([this, track, name]() {
                        QString qmsg;
                        try {
                            py::gil_scoped_acquire acquire;
                            std::string msg = m_pyServiceManager.attr("create_playlist_and_add")(
                                trackDataToPyDict(track), "Spotify", name.toStdString()
                            ).cast<std::string>();
                            qmsg = QString::fromStdString(msg);
                        } catch (const std::exception& e) {
                            qmsg = QString("Ошибка: %1").arg(e.what());
                        }
                        QMetaObject::invokeMethod(this, [this, qmsg]() {
                            showStatusToast(qmsg);
                            refreshSidebarPlaylistsAsync();
                        }, Qt::QueuedConnection);
                    }).detach();
                }
            });

            menu.addSeparator();
            QAction* actLocalPl = menu.addAction(tr("💾 Добавить в Локальный плейлист..."));
            connect(actLocalPl, &QAction::triggered, this, [this, track]() {
                bool ok = false;
                QString name = ModalPanel::getText(
                    this, tr("Локальный плейлист Melodia"), "Название локального плейлиста:", QLineEdit::Normal, tr("Мой локальный плейлист"), &ok
                );
                if (ok && !name.trimmed().isEmpty()) {
                    std::thread([this, track, name]() {
                        QString qmsg;
                        try {
                            py::gil_scoped_acquire acquire;
                            qmsg = QString::fromStdString(
                                m_pyServiceManager.attr("add_track_to_local_playlist")(
                                    trackDataToPyDict(track), name.toStdString()
                                ).cast<std::string>()
                            );
                        } catch (const std::exception& e) {
                            qmsg = QString("Ошибка: %1").arg(e.what());
                        }
                        QMetaObject::invokeMethod(this, [this, qmsg]() {
                            m_tabTrackCache.clear();
                            showStatusToast(qmsg);
                            refreshSidebarPlaylistsAsync();
                        }, Qt::QueuedConnection);
                    }).detach();
                }
            });

            menu.exec(globalPos);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onAddEntirePlaylistMenu(const QList<TrackItemData>& tracks, const QString& defaultTitle, const QPoint& globalPos) {
    if (tracks.isEmpty()) return;
    QMenu menu(this);
    QAction* actYm = menu.addAction(tr("🟡 Сохранить весь плейлист в Яндекс Музыку..."));
    QAction* actSp = menu.addAction(tr("🟢 Сохранить весь плейлист в Spotify..."));
    QAction* actLoc = menu.addAction(tr("💾 Сохранить весь плейлист в Локальный плейлист..."));

    QAction* chosen = menu.exec(globalPos);
    QString targetSrv;
    if (chosen == actYm) targetSrv = "Yandex";
    else if (chosen == actSp) targetSrv = "Spotify";
    else if (chosen == actLoc) targetSrv = "Local";
    else return;

    bool ok = false;
    QString cleanDef = defaultTitle;
    cleanDef.remove(QRegularExpression("\\s*\\(\\d+\\)$"));
    QString name = ModalPanel::getText(
        this, tr("Сохранить плейлист"), tr("Название плейлиста:"), QLineEdit::Normal, cleanDef, &ok
    );
    if (!ok || name.trimmed().isEmpty()) return;

    showStatusToast(tr("Сохраняем плейлист «%1»...").arg(name.trimmed()));
    std::thread([this, tracks, targetSrv, name]() {
        QString qmsg;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list pyList;
            for (const auto& t : tracks) {
                pyList.append(trackDataToPyDict(t));
            }
            qmsg = QString::fromStdString(
                m_pyServiceManager.attr("add_playlist_tracks_to_service")(
                    pyList, targetSrv.toStdString(), name.trimmed().toStdString()
                ).cast<std::string>()
            );
        } catch (const std::exception& e) {
            qmsg = QString("Ошибка сохранения плейлиста: %1").arg(e.what());
        }
        QMetaObject::invokeMethod(this, [this, qmsg]() {
            m_tabTrackCache.clear();
            showStatusToast(qmsg);
            refreshSidebarPlaylistsAsync();
        }, Qt::QueuedConnection);
    }).detach();
}

// ==================== ВКЛАДКА «ПЛЕЙЛИСТЫ / МЕДИАТЕКА» ====================

void MainWindow::onOpenPlaylistsTab() {
    m_showingWave = false;
    m_searchDebounceTimer->stop();
    ++m_viewRequestId;
    closeEmbeddedSettingsIfOpen();
    m_activeService = "Playlists";
    m_settings.lastActiveTab = "Playlists";
    m_isMergedLibrary = false;

    m_mergeLibraryBtn->blockSignals(true);
    m_mergeLibraryBtn->setChecked(false);
    m_mergeLibraryBtn->blockSignals(false);

    m_tabYandexBtn->setChecked(false);
    m_tabSpotifyBtn->setChecked(false);
    m_tabLocalBtn->setChecked(false);
    if (m_tabPlaylistsBtn) {
        m_tabPlaylistsBtn->setChecked(true);
    }
    syncNavigationHighlight();

    if (m_playlistHeaderActions) m_playlistHeaderActions->hide();
    if (m_trackListHeaderLabel) m_trackListHeaderLabel->setText(MainWindow::tr("Плейлисты и медиатека"));
    if (m_centerStack) m_centerStack->setCurrentIndex(1);

    onReloadAllLibraryPlaylists();
}

void MainWindow::onReloadAllLibraryPlaylists() {
    std::thread([this]() {
        QList<PlaylistCardData> cards;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list rawPls = m_pyServiceManager.attr("get_all_library_playlists")();
            for (auto item : rawPls) {
                py::dict d = py::cast<py::dict>(item);
                PlaylistCardData c;
                c.id = QString::fromStdString(d.contains("id") ? py::str(d["id"]).cast<std::string>() : "");
                c.remoteId = QString::fromStdString(d.contains("remote_id") ? py::str(d["remote_id"]).cast<std::string>() : "");
                c.title = QString::fromStdString(d.contains("title") ? py::str(d["title"]).cast<std::string>() : "Плейлист");
                c.author = QString::fromStdString(d.contains("author") ? py::str(d["author"]).cast<std::string>() : "");
                c.trackCount = d.contains("track_count") ? d["track_count"].cast<int>() : 0;
                c.coverUrl = QString::fromStdString(d.contains("cover_url") ? py::str(d["cover_url"]).cast<std::string>() : "");
                c.coverPath = QString::fromStdString(d.contains("cover_path") ? py::str(d["cover_path"]).cast<std::string>() : "");
                c.service = QString::fromStdString(d.contains("service") ? py::str(d["service"]).cast<std::string>() : "Spotify");
                cards.append(c);
            }
        } catch (...) {}

        QMetaObject::invokeMethod(this, [this, cards]() {
            if (m_playlistsView) {
                m_playlistsView->setPlaylists(cards, m_settings.showPlaylistCovers, m_settings.accentColor, m_effectiveTextColor);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onSearchSpotifyPlaylists(const QString& queryOrUrl) {
    if (queryOrUrl.isEmpty()) {
        onReloadAllLibraryPlaylists();
        return;
    }
    showStatusToast(tr("Ищем плейлисты Spotify..."));
    std::thread([this, queryOrUrl]() {
        QList<PlaylistCardData> cards;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list rawPls = m_pyServiceManager.attr("search_spotify_playlists")(queryOrUrl.toStdString());
            for (auto item : rawPls) {
                py::dict d = py::cast<py::dict>(item);
                PlaylistCardData c;
                c.id = QString::fromStdString(d.contains("id") ? py::str(d["id"]).cast<std::string>() : "");
                c.remoteId = QString::fromStdString(d.contains("remote_id") ? py::str(d["remote_id"]).cast<std::string>() : "");
                c.title = QString::fromStdString(d.contains("title") ? py::str(d["title"]).cast<std::string>() : "Плейлист");
                c.author = QString::fromStdString(d.contains("author") ? py::str(d["author"]).cast<std::string>() : "Spotify");
                c.trackCount = d.contains("track_count") ? d["track_count"].cast<int>() : 0;
                c.coverUrl = QString::fromStdString(d.contains("cover_url") ? py::str(d["cover_url"]).cast<std::string>() : "");
                c.coverPath = QString::fromStdString(d.contains("cover_path") ? py::str(d["cover_path"]).cast<std::string>() : "");
                c.service = QString::fromStdString(d.contains("service") ? py::str(d["service"]).cast<std::string>() : "Spotify");
                cards.append(c);
            }
        } catch (...) {}

        QMetaObject::invokeMethod(this, [this, cards, queryOrUrl]() {
            if (m_playlistsView) {
                m_playlistsView->setPlaylists(cards, m_settings.showPlaylistCovers, m_settings.accentColor, m_effectiveTextColor);
            }
            bool isDirectUrl = queryOrUrl.contains("spotify.com/playlist/", Qt::CaseInsensitive) ||
                               queryOrUrl.contains("spotify:playlist:", Qt::CaseInsensitive);
            if (isDirectUrl && !cards.isEmpty()) {
                refreshSidebarPlaylistsAsync();
                onOpenCustomPlaylistTracks(cards.first());
                showStatusToast(tr("Открыт плейлист «%1»").arg(cards.first().title));
            } else {
                showStatusToast(tr("Найдено плейлистов: %1").arg(cards.size()));
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onOpenCustomPlaylistTracks(const PlaylistCardData& playlist) {
    m_trackListHeaderLabel->setText(tr("Загрузка плейлиста «%1»...").arg(playlist.title));
    if (m_centerStack) m_centerStack->setCurrentIndex(0);

    const uint64_t viewReqId = ++m_viewRequestId;
    std::thread([this, playlist, viewReqId]() {
        QList<TrackItemData> parsed;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::dict meta;
            meta["id"] = playlist.id.toStdString();
            meta["remote_id"] = playlist.remoteId.toStdString();
            meta["title"] = playlist.title.toStdString();
            meta["service"] = playlist.service.toStdString();
            py::list res = m_pyServiceManager.attr("open_custom_playlist_tracks")(meta);
            parsed = parsePyTrackList(res);
        } catch (...) {}

        QMetaObject::invokeMethod(this, [this, parsed, playlist, viewReqId]() {
            if (viewReqId != m_viewRequestId.load()) return;
            populateTrackList(parsed, QString("%1 (%2)").arg(playlist.title).arg(parsed.size()), true);
        }, Qt::QueuedConnection);
    }).detach();
}

// ==================== СКАЧИВАНИЕ ТРЕКОВ И ПЛЕЙЛИСТОВ (OFFLINE) ====================

void MainWindow::onDownloadTrackRequested(const TrackItemData& track) {
    QString outDir = m_settings.downloadFolder;
    showStatusToast(tr("⬇ Скачивание: %1 — %2...").arg(track.artist, track.title));

    std::thread([this, track, outDir]() {
        QString msg = "Ошибка скачивания";
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::dict res = m_pyServiceManager.attr("download_track_to_disk")(
                trackDataToPyDict(track),
                outDir.toStdString()
            );
            if (res.contains("message")) {
                msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
            }
        } catch (const std::exception& e) {
            msg = QString("Ошибка: %1").arg(e.what());
        }
        QMetaObject::invokeMethod(this, [this, msg]() {
            m_tabTrackCache.remove("Local::all_local");
            showStatusToast(msg);
            pollPythonDebugLogs();
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onDownloadEntirePlaylistRequested(const QList<TrackItemData>& tracks, const QString& playlistTitle) {
    if (tracks.isEmpty()) return;
    QString outDir = m_settings.downloadFolder;
    showStatusToast(tr("⬇ Скачивание плейлиста (%1 треков)...").arg(tracks.size()));

    std::thread([this, tracks, playlistTitle, outDir]() {
        QString msg = "Ошибка скачивания плейлиста";
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list pyList;
            for (const auto& t : tracks) {
                pyList.append(trackDataToPyDict(t));
            }
            py::dict res = m_pyServiceManager.attr("download_playlist_to_disk")(
                pyList,
                playlistTitle.toStdString(),
                outDir.toStdString()
            );
            if (res.contains("message")) {
                msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
            }
        } catch (const std::exception& e) {
            msg = QString("Ошибка: %1").arg(e.what());
        }
        QMetaObject::invokeMethod(this, [this, msg]() {
            m_tabTrackCache.remove("Local::all_local");
            showStatusToast(msg);
            pollPythonDebugLogs();
        }, Qt::QueuedConnection);
    }).detach();
}

// ==================== РАДИО ПО ТРЕКУ И КОНТЕКСТНОЕ МЕНЮ ====================

void MainWindow::onStartTrackRadio(const TrackItemData& track) {
    m_trackListHeaderLabel->setText(tr("Радио по треку «%1» — подбираем...").arg(track.title));

    const uint64_t viewReqId = ++m_viewRequestId;

    std::thread([this, track, viewReqId]() {
        QList<TrackItemData> parsed;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list radioTracks = m_pyServiceManager.attr("get_track_radio")(trackDataToPyDict(track));
            parsed = parsePyTrackList(radioTracks);
        } catch (const std::exception& e) {
            qWarning("Ошибка радио по треку: %s", e.what());
            return;
        }

        QMetaObject::invokeMethod(this, [this, parsed, track, viewReqId]() {
            if (viewReqId != m_viewRequestId.load()) return;
            populateTrackList(parsed, QString("Радио по треку «%1 — %2»").arg(track.artist, track.title));
            showStatusToast(tr("Запущено радио по треку «%1»").arg(track.title));
            if (!parsed.isEmpty()) {
                playTrackAtRow(0);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onTrackListContextMenu(const QPoint& pos) {
    QListWidgetItem* item = m_trackListWidget->itemAt(pos);
    if (!item) return;
    auto* rowWidget = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(item));
    if (!rowWidget) return;

    TrackItemData track = rowWidget->trackData();
    int row = m_trackListWidget->row(item);

    QMenu menu(this);
    QAction* actPlay = menu.addAction(MainWindow::tr("Воспроизвести"));
    QAction* actDownload = menu.addAction(tr("Скачать на диск (MP3)"));
    QAction* actRadio = menu.addAction(tr("Запустить радио по треку"));
    menu.addSeparator();
    QAction* actLikeYm = menu.addAction(tr("В «Мне нравится» (Яндекс)"));
    QAction* actLikeSp = menu.addAction(tr("В «Любимые треки» (Spotify)"));
    QAction* actAddPl = menu.addAction(MainWindow::tr("Добавить в плейлист..."));

    QAction* chosen = menu.exec(m_trackListWidget->viewport()->mapToGlobal(pos));
    if (chosen == actPlay) playTrackAtRow(row);
    else if (chosen == actDownload) onDownloadTrackRequested(track);
    else if (chosen == actRadio) onStartTrackRadio(track);
    else if (chosen == actLikeYm) onTrackLikeRequested(track, "Yandex");
    else if (chosen == actLikeSp) onTrackLikeRequested(track, "Spotify");
    else if (chosen == actAddPl) onAddToPlaylistMenu(track, m_trackListWidget->viewport()->mapToGlobal(pos));
}

// ==================== ВОСПРОИЗВЕДЕНИЕ + ФОНОВАЯ ПРЕДЗАГРУЗКА ====================

void MainWindow::onTrackItemClicked(QListWidgetItem* item) {
    if (!item) return;
    int row = m_trackListWidget->row(item);
    auto* rowWidget = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(item));
    if (!rowWidget) return;

    const TrackItemData& clickedTrack = rowWidget->trackData();
    bool isSamePlaying = m_hasCurrentTrack && !m_isLoadingTrack.load() &&
        clickedTrack.matches(m_currentTrack) &&
        (m_isPaused || audio_is_playing() || (m_isPluginPlayback && m_playbackManager && m_playbackManager->activePlaybackState().isPlaying));
    if (isSamePlaying) {
        onPlayPauseClicked();
        return;
    }

    playTrackAtRow(row);
}

void MainWindow::prefetchTrackInQueue(int targetQueueIndex) {
    if (targetQueueIndex < 0 || targetQueueIndex >= m_playQueue.size()) return;
    const TrackItemData& nextTr = m_playQueue[targetQueueIndex];
    if (nextTr.service == "Spotify" || nextTr.url.isEmpty()) return;

    appendDebugLog(QString("[PreFetch] Старт предзагрузки за 15с: %1 — %2").arg(nextTr.artist, nextTr.title));

    const auto requestId = m_playRequestId.load();
    std::thread([this, targetQueueIndex, nextTr, requestId]() {
        QString warmedUrl;
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                warmedUrl = QString::fromStdString(
                    m_pyServiceManager.attr("prefetch_stream")(nextTr.url.toStdString()).cast<std::string>()
                );
            }
        } catch (...) {}

        if (!warmedUrl.isEmpty()) {
            QMetaObject::invokeMethod(this, [this, targetQueueIndex, warmedUrl, requestId]() {
                if (requestId != m_playRequestId.load()) return;
                m_prefetchedQueueIndex = targetQueueIndex;
                m_prefetchedUrl = warmedUrl;
                appendDebugLog(QString("[PreFetch] Поток прогрет (512 КБ в RAM): qIdx=%1 -> %2").arg(targetQueueIndex).arg(warmedUrl));
            }, Qt::QueuedConnection);
        }
    }).detach();
}

void MainWindow::prefetchNextTrackInQueue(int currentQueueIndex) {
    int nextIdx = currentQueueIndex + 1;
    if (nextIdx < 0 || nextIdx >= m_playQueue.size()) return;
    prefetchTrackInQueue(nextIdx);
}

void MainWindow::playTrackAtRow(int row) {
    if (row < 0 || row >= m_displayedTracks.size()) return;
    // Фиксируем независимую очередь воспроизведения m_playQueue при клике в текущем списке
    m_playingWave = m_showingWave;
    m_playQueue = m_displayedTracks;
    m_prefetchedQueueIndex = -1;
    playTrackFromQueue(row);
}

void MainWindow::playTrackFromQueue(int queueIndex) {
    if (queueIndex < 0 || queueIndex >= m_playQueue.size()) return;

    m_playQueueIndex = queueIndex;
    m_waitingForWave = false;
    if (m_playingWave && m_playQueue.size() - queueIndex - 1 <= 5 && m_settings.repeatMode != 2) {
        requestWave(m_waveSource, false);
    }
    TrackItemData tr = m_playQueue[queueIndex];

    const auto source = m_preferredPlaybackSource == "Auto" && m_settings.yandexToken.isEmpty() &&
        m_spotifySoloist->isAvailable() ? QString("Spotify") : m_preferredPlaybackSource;
    const auto preferred = tr.sources.constFind(source);
    if (preferred != tr.sources.cend()) {
        tr.service = preferred.key();
        tr.trackId = preferred->trackId;
        tr.url = preferred->url;
        if (tr.service != m_playQueue[queueIndex].service) {
            tr.albumId.clear();
            tr.albumName.clear();
        }
    }
    syncSourceSwitcherButtons(tr.service);

    if (tr.service != "Spotify" && tr.service == m_playQueue[queueIndex].service &&
        m_prefetchedQueueIndex == queueIndex && !m_prefetchedUrl.isEmpty()) {
        tr.url = m_prefetchedUrl;
        appendDebugLog(QString("[Gapless] Мгновенный запуск предзагруженного трека: %1").arg(tr.title));
    }

    m_prefetchedQueueIndex = -1;
    m_prefetchedUrl.clear();
    m_nextTrackPrefetched = false;
    m_plannedShuffleNextIndex = -1;
    m_loggedStartupLatency = false;

    uint64_t reqId = ++m_playRequestId;
    m_loadingStartTimestampMs = QDateTime::currentMSecsSinceEpoch();
    m_trackStartTimestampMs = 0;

    if (tr.service == "Spotify" && m_playbackManager) {
        appendDebugLog(QString("[MainWindow] Маршрутизация Spotify: title=\"%1\", artist=\"%2\"")
                           .arg(tr.title, tr.artist));
        if (m_playbackManager->selectActivePlugin(m_spotifySoloist->pluginId())) {
            m_pendingPluginTrack = tr;
            m_hasPendingPluginTrack = true;
            m_isPluginPlayback = true;
            m_pluginPlayRequestId = reqId;
            m_uiSeekIgnoreUntilMs = 0;
            m_isLoadingTrack.store(true);
            audio_stop();
            setPlaybackStatusText(MainWindow::tr("Подключение к Spotify Soloist…"));
            updateActiveTrackVisuals();

            m_playbackManager->playTrack(tr);
            return;
        }
    }

    // Ветка 2: Яндекс Музыка или Локальный файл -> нативный Rust DSP-движок
    audio_stop();
    m_nativePlaybackRetried = false;
    m_nativeResumePositionMs = 0;
    m_hasPendingPluginTrack = false;
    m_currentTrack = tr;
    m_hasCurrentTrack = true;
    m_isPaused = false;
    m_hasStartedPlaying = false;

    setPlaybackStatusText(MainWindow::tr("Буферизация..."));
    applyConfirmedTrackToDeck(tr);

    if (m_isPluginPlayback && m_playbackManager) {
        m_playbackManager->clearActivePlugin();
    }
    m_isPluginPlayback = false;
    m_uiSeekIgnoreUntilMs = 0;
    m_isLoadingTrack.store(true);
    updateActiveTrackVisuals();
    prefetchNextTrackInQueue(queueIndex);
    resolveNativePlayback(tr, reqId);
}

void MainWindow::requestUnifiedSeekMs(uint64_t targetMs) {
    if (!m_hasCurrentTrack) return;

    if (m_isPluginPlayback && m_playbackManager) {
        m_uiSeekTargetMs = targetMs;
        m_uiSeekIgnoreUntilMs = QDateTime::currentMSecsSinceEpoch() + 1400;
        if (m_elapsedTimeLabel) m_elapsedTimeLabel->setText(formatTimeMmSs(targetMs));
        m_playbackManager->seekToMs(targetMs);
        return;
    }

    uint64_t prevPosMs = audio_get_position_ms();
    m_uiSeekTargetMs = targetMs;
    m_uiSeekIgnoreUntilMs = QDateTime::currentMSecsSinceEpoch() + 1500;
    if (m_elapsedTimeLabel) m_elapsedTimeLabel->setText(formatTimeMmSs(targetMs));

    if (!audio_seek_ms(targetMs)) {
        m_uiSeekIgnoreUntilMs = 0;
        uint64_t actual = audio_get_position_ms();
        if (actual == 0) actual = prevPosMs;
        uint64_t dur = audio_get_duration_ms();
        if (dur == 0) dur = m_currentTrack.durationMs;
        if (m_elapsedTimeLabel) m_elapsedTimeLabel->setText(formatTimeMmSs(actual));
        if (m_seekSlider && dur > 0) {
            m_seekSlider->setValue(qBound(0, static_cast<int>((actual * 1000ULL) / dur), 1000));
        }
        showStatusToast(MainWindow::tr("Перемотка недоступна для текущего аудиопотока"));
    }
}

void MainWindow::handleNativePlaybackFailure(const QString& message, uint64_t positionMs) {
    const auto request = ++m_playRequestId;
    m_hasStartedPlaying = false;
    audio_stop();
    if (m_currentTrack.service == "Yandex" && !m_nativePlaybackRetried) {
        m_nativePlaybackRetried = true;
        if (positionMs > 0) m_nativeResumePositionMs = positionMs;
        m_isLoadingTrack.store(true);
        m_loadingStartTimestampMs = QDateTime::currentMSecsSinceEpoch();
        setPlaybackStatusText(MainWindow::tr("Восстанавливаем поток…"));
        const auto track = m_currentTrack;
        QTimer::singleShot(400, this, [this, track, request] {
            if (request == m_playRequestId.load()) resolveNativePlayback(track, request, true);
        });
    } else {
        m_isLoadingTrack.store(false);
        m_nativeResumePositionMs = 0;
        setPlaybackStatusText(MainWindow::tr("Ошибка сети"));
        showStatusToast(message);
        updateActiveTrackVisuals();
    }
}

void MainWindow::resolveNativePlayback(const TrackItemData& tr, uint64_t reqId, bool refresh) {
    std::thread([this, tr, reqId, refresh]() {
        QString playableUrl = tr.url;
        QString sourceLabel;
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                const auto raw = refresh && tr.trackId.startsWith("ym_")
                    ? "ym_track://" + tr.trackId.mid(3) : tr.url;
                std::string resolved = m_pyServiceManager.attr("resolve_direct_stream")(
                    raw.toStdString(), refresh
                ).cast<std::string>();
                playableUrl = QString::fromStdString(resolved);
                if (py::hasattr(m_pyServiceManager, "get_stream_source_label")) {
                    sourceLabel = QString::fromStdString(
                        m_pyServiceManager.attr("get_stream_source_label")(raw.toStdString()).cast<std::string>()
                    );
                }
            }
        } catch (const std::exception& e) {
            qWarning("Ошибка резолвинга потока: %s", e.what());
        }

        if (reqId != m_playRequestId.load()) {
            return;
        }

        if (playableUrl.isEmpty()) {
            QMetaObject::invokeMethod(this, [this, reqId]() {
                if (reqId != m_playRequestId.load()) return;
                handleNativePlaybackFailure(MainWindow::tr("Поток недоступен"));
            }, Qt::QueuedConnection);
            return;
        }

        if (!sourceLabel.isEmpty()) {
            QMetaObject::invokeMethod(this, [this, tr, reqId, sourceLabel]() {
                if (reqId != m_playRequestId.load()) return;
                if (m_nowPlayingServiceBadge) {
                    m_nowPlayingServiceBadge->setText(QString("%1  •  %2").arg(tr.artist, sourceLabel));
                }
            }, Qt::QueuedConnection);
        }

        QMetaObject::invokeMethod(this, [this, playableUrl, reqId]() {
            if (reqId == m_playRequestId.load()) {
                audio_play(playableUrl.toUtf8().constData());
            }
        }, Qt::QueuedConnection);

        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                m_pyServiceManager.attr("update_discord_presence")(
                    tr.title.toStdString(),
                    tr.artist.toStdString(),
                    tr.service.toStdString(),
                    false,
                    tr.coverUrl.toStdString()
                );
            }
        } catch (...) {}

        QMetaObject::invokeMethod(this, [this, tr, reqId]() {
            if (reqId != m_playRequestId.load()) return;
            if (m_settings.trayNotifications && m_trayIcon) {
                m_trayIcon->showMessage(
                    tr.title,
                    QString("%1 [%2] • Melodia").arg(tr.artist, tr.service),
                    QSystemTrayIcon::Information,
                    2000
                );
            }
        }, Qt::QueuedConnection);
    }).detach();
}

// ==================== ВСПЛЫВАЮЩИЙ TOAST ====================

void MainWindow::positionToastLabel() {
    if (!m_toastLabel) return;
    m_toastLabel->adjustSize();
    int w = qBound(220, m_toastLabel->sizeHint().width() + 36, width() - 80);
    int h = 38;
    int x = (width() - w) / 2;
    int y = height() - 104 - h;
    m_toastLabel->setGeometry(x, y, w, h);
}

void MainWindow::showStatusToast(const QString& message) {
    if (!m_toastLabel || !m_toastOpacity) return;

    m_toastLabel->setText(message);
    positionToastLabel();
    m_toastLabel->show();
    m_toastLabel->raise();

    QRect endRect = m_toastLabel->geometry();
    QRect startRect = endRect.translated(0, 12);

    auto* group = new QParallelAnimationGroup(this);
    auto* fade = new QPropertyAnimation(m_toastOpacity, "opacity", group);
    fade->setDuration(155);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);

    auto* slide = new QPropertyAnimation(m_toastLabel, "geometry", group);
    slide->setDuration(155);
    slide->setStartValue(startRect);
    slide->setEndValue(endRect);
    slide->setEasingCurve(QEasingCurve::OutCubic);

    group->addAnimation(fade);
    group->addAnimation(slide);
    group->start(QAbstractAnimation::DeleteWhenStopped);

    m_toastHideTimer->start();
}

void MainWindow::onPlayPauseClicked() {
    if (m_isPluginPlayback && m_playbackManager && (m_hasCurrentTrack || m_hasPendingPluginTrack)) {
        m_playbackManager->togglePlayPause();
        return;
    }

    if (!m_hasCurrentTrack || (!m_isPaused && !audio_is_playing() && !m_isLoadingTrack.load())) {
        if (!m_playQueue.isEmpty() && m_playQueueIndex >= 0 && m_playQueueIndex < m_playQueue.size()) {
            playTrackFromQueue(m_playQueueIndex);
            return;
        }
        int row = m_trackListWidget->currentRow();
        if (row < 0 && !m_displayedTracks.isEmpty()) row = 0;
        if (row >= 0) {
            playTrackAtRow(row);
        }
        return;
    }

    m_isPaused = audio_toggle_pause();
    setPlaybackStatusText(m_isPaused ? MainWindow::tr("Пауза") : MainWindow::tr("Воспроизведение"));
    m_nowPlayingServiceBadge->setText(
        m_isPaused
            ? QString("На паузе  •  %1").arg(m_currentTrack.artist)
            : QString("%1  •  %2").arg(m_currentTrack.artist, m_currentTrack.service)
    );
    updateActiveTrackVisuals();

    TrackItemData tr = m_currentTrack;
    bool paused = m_isPaused;
    std::thread([this, tr, paused]() {
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
        m_pyServiceManager.attr("update_discord_presence")(
            tr.title.toStdString(),
            tr.artist.toStdString(),
            tr.service.toStdString(),
            paused,
            tr.coverUrl.toStdString()
        );
            }
        } catch (...) {}
    }).detach();
}

void MainWindow::onStopClicked() {
    m_waitingForWave = false;
    m_playRequestId.fetch_add(1);
    m_isLoadingTrack.store(false);
    m_hasStartedPlaying = false;
    m_isPaused = false;
    m_hasCurrentTrack = false;

    const bool stopPlugin = std::exchange(m_isPluginPlayback, false);
    if (stopPlugin && m_playbackManager) {
        if (m_spotifySoloist) m_playbackManager->clearActivePlugin();
        else m_playbackManager->stop();
    }
    m_uiSeekIgnoreUntilMs = 0;
    audio_stop();

    if (m_seekSlider) m_seekSlider->setValue(0);
    if (m_elapsedTimeLabel) m_elapsedTimeLabel->setText("00:00");
    if (m_totalTimeLabel) m_totalTimeLabel->setText("00:00");
    setPlaybackStatusText(MainWindow::tr("Ожидание"));
    m_nowPlayingTitle->setText(MainWindow::tr("Ничего не играет"));
    m_nowPlayingServiceBadge->setText(MainWindow::tr("Выбери трек"));
    updateActiveTrackVisuals();

    std::thread([this]() {
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
        m_pyServiceManager.attr("clear_discord_presence")();
            }
        } catch (...) {}
    }).detach();
}

void MainWindow::onNextTrackClicked() {
    if (m_playQueue.isEmpty()) {
        if (m_isPluginPlayback && m_playbackManager && m_hasCurrentTrack) {
            m_isLoadingTrack.store(true);
            setPlaybackStatusText(MainWindow::tr("Переключение трека в Spotify..."));
            m_playbackManager->skipNext();
            return;
        }
        if (!m_displayedTracks.isEmpty()) playTrackAtRow(0);
        return;
    }

    if (!m_playingWave && m_playQueue.size() == 1 && m_isPluginPlayback && m_playbackManager && m_hasCurrentTrack) {
        m_isLoadingTrack.store(true);
        setPlaybackStatusText(MainWindow::tr("Переключение трека в Spotify..."));
        m_playbackManager->skipNext();
        return;
    }

    int nextIdx = -1;
    if (m_settings.repeatMode == 2) {
        nextIdx = (m_playQueueIndex + 1) % m_playQueue.size();
    } else {
        nextIdx = computeNextQueueIndex();
        m_plannedShuffleNextIndex = -1;
        if (nextIdx < 0) {
            if (m_playingWave) {
        requestWave(m_waveSource, false);
        return;
            }
            nextIdx = 0;
        }
    }
    playTrackFromQueue(nextIdx);
}

void MainWindow::onPrevTrackClicked() {
    uint64_t posMs = (m_isPluginPlayback && m_playbackManager)
        ? m_playbackManager->activePlaybackState().positionMs
        : audio_get_position_ms();

    if (m_playQueue.isEmpty()) {
        if (m_isPluginPlayback && m_playbackManager && m_hasCurrentTrack) {
            m_isLoadingTrack.store(true);
            setPlaybackStatusText(MainWindow::tr("Переключение трека в Spotify..."));
            m_playbackManager->skipPrevious();
            return;
        }
        if (!m_displayedTracks.isEmpty()) playTrackAtRow(0);
        return;
    }

    if (!m_playingWave && m_playQueue.size() == 1 && m_isPluginPlayback && m_playbackManager && m_hasCurrentTrack) {
        if (posMs > 3500) {
            requestUnifiedSeekMs(0);
            return;
        }
        m_isLoadingTrack.store(true);
        setPlaybackStatusText(MainWindow::tr("Переключение трека в Spotify..."));
        m_playbackManager->skipPrevious();
        return;
    }

    if (posMs > 3500 && m_playQueueIndex >= 0 && m_playQueueIndex < m_playQueue.size()) {
        playTrackFromQueue(m_playQueueIndex);
        return;
    }
    int prevIdx = m_playQueueIndex - 1;
    if (prevIdx < 0) prevIdx = m_playQueue.size() - 1;
    playTrackFromQueue(prevIdx);
}

void MainWindow::onOpenSettingsModal(int initialTab) {
    if (!m_centerStack || !m_settingsView) return;
    m_searchDebounceTimer->stop();

    // Повторное нажатие на шестерёнку закрывает встроенные настройки и возвращает список треков
    if (m_centerStack->currentIndex() == 2 && initialTab == 0 && m_lastSettingsTab == 0) {
        onCloseEmbeddedSettings();
        return;
    }

    m_lastSettingsTab = initialTab;
    m_settingsView->setCurrentTab(initialTab);


    if (m_playlistHeaderActions) m_playlistHeaderActions->hide();
    if (m_trackListHeaderLabel) m_trackListHeaderLabel->setText(MainWindow::tr("Настройки"));
    m_centerStack->setCurrentIndex(2);

    if (m_edgeGearBtn) {
        m_edgeGearBtn->blockSignals(true);
        m_edgeGearBtn->setChecked(true);
        m_edgeGearBtn->blockSignals(false);
    }
}

void MainWindow::onCloseEmbeddedSettings() {
    if (!m_centerStack || m_centerStack->currentIndex() != 2) return;
    saveSettingsToDisk();
    if (m_edgeGearBtn) {
        m_edgeGearBtn->blockSignals(true);
        m_edgeGearBtn->setChecked(false);
        m_edgeGearBtn->blockSignals(false);
    }
    if (m_activeService == "Home") {
        onShowHome();
    } else if (m_activeService == "Playlists") {
        if (m_trackListHeaderLabel) m_trackListHeaderLabel->setText(MainWindow::tr("Плейлисты и медиатека"));
        m_centerStack->setCurrentIndex(1);
    } else {
        if (m_trackListHeaderLabel && !m_currentHeaderPlaylistTitle.isEmpty()) {
            m_trackListHeaderLabel->setText(m_currentHeaderPlaylistTitle);
        }
        m_centerStack->setCurrentIndex(0);
        if (m_showingWave) renderWave();
    }
}

void MainWindow::closeEmbeddedSettingsIfOpen() {
    if (m_centerStack && m_centerStack->currentIndex() == 2) {
        saveSettingsToDisk();
        if (m_edgeGearBtn) {
            m_edgeGearBtn->blockSignals(true);
            m_edgeGearBtn->setChecked(false);
            m_edgeGearBtn->blockSignals(false);
        }
    }
}

void MainWindow::onWindowOpacityChanged(int opacity) {
    m_settings.windowOpacity = qBound(0, opacity, 100);
    setUpdatesEnabled(false);
    applyWin11DwmAttributes();
    setUpdatesEnabled(true);
    update();
}

void MainWindow::onWindowResolutionChanged(int width, int height) {
    applyTargetWindowSize(width, height, true);
    showStatusToast(tr("Размер окна Melodia: %1 × %2").arg(this->width()).arg(this->height()));
}

void MainWindow::onReloadPluginsRequested() {
    std::thread([this]() {
        int count = 0;
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                py::list loaded = m_pyServiceManager.attr("reload_plugins")();
                count = static_cast<int>(loaded.size());
            }
        } catch (const std::exception& e) {
            qWarning("Ошибка перезагрузки плагинов: %s", e.what());
        }
        QMetaObject::invokeMethod(this, [this, count]() {
            pollPythonDebugLogs();
            showStatusToast(tr("Плагины перезагружены (активно: %1)").arg(count));
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onPluginToggled(const QString& pluginName, bool enabled) {
    saveSettingsToDisk();
    std::thread([this, pluginName, enabled]() {
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                m_pyServiceManager.attr("set_plugin_enabled")(pluginName.toStdString(), enabled);
            }
        } catch (...) {}
        QMetaObject::invokeMethod(this, [this, pluginName, enabled]() {
            pollPythonDebugLogs();
            showStatusToast((enabled ? tr("Плагин «%1» включён") : tr("Плагин «%1» отключён")).arg(pluginName));
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onGistUploadRequested(const QString& token, const QString& gistId) {
    if (qApp->property("previewOnboarding").toBool()) return;
    const QPointer<SettingsDialog> dlg = m_settingsView;
    m_settings.githubToken = token;
    m_settings.githubGistId = gistId;
    saveSettingsToDisk();

    QFile f("config/settings.json");
    QString rawJson = "{}";
    if (f.open(QFile::ReadOnly)) {
        rawJson = QString::fromUtf8(f.readAll());
    }

    std::thread([this, token, gistId, rawJson, dlg]() {
        bool ok = false;
        QString newId = gistId;
        QString msg = "Ошибка облачной синхронизации";
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                py::module_ jsonMod = py::module_::import("json");
                py::dict settingsDict = jsonMod.attr("loads")(rawJson.toStdString());
                py::dict res = m_pyServiceManager.attr("sync_profile_to_gist")(
                    token.toStdString(), gistId.toStdString(), settingsDict
                );
                ok = res.contains("ok") ? res["ok"].cast<bool>() : false;
                if (res.contains("gist_id")) newId = QString::fromStdString(py::str(res["gist_id"]).cast<std::string>());
                if (res.contains("message")) msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
            }
        } catch (const std::exception& e) {
            msg = QString("Ошибка Gist: %1").arg(e.what());
        }

        QMetaObject::invokeMethod(this, [this, ok, newId, msg, dlg]() {
            if (ok && !newId.isEmpty()) {
                m_settings.githubGistId = newId;
                saveSettingsToDisk();
            }
            if (dlg) dlg->setCloudSyncStatusText(msg, ok ? newId : QString());
            showStatusToast(msg);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onGistDownloadRequested(const QString& token, const QString& gistId) {
    const QPointer<SettingsDialog> dlg = m_settingsView;
    std::thread([this, token, gistId, dlg]() {
        bool ok = false;
        QString msg = "Ошибка загрузки из Gist";
        QString importedSettingsJson;
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                py::dict res = m_pyServiceManager.attr("restore_profile_from_gist")(
                    token.toStdString(), gistId.toStdString()
                );
                ok = res.contains("ok") ? res["ok"].cast<bool>() : false;
                if (res.contains("message")) msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
                if (ok && res.contains("settings")) {
                    py::module_ jsonMod = py::module_::import("json");
                    importedSettingsJson = QString::fromStdString(
                        jsonMod.attr("dumps")(res["settings"]).cast<std::string>()
                    );
                }
            }
        } catch (const std::exception& e) {
            msg = QString("Ошибка Gist: %1").arg(e.what());
        }

        QMetaObject::invokeMethod(this, [this, ok, msg, importedSettingsJson, token, gistId, dlg]() mutable {
            if (ok && !importedSettingsJson.isEmpty()) {
                const auto imported = QJsonDocument::fromJson(importedSettingsJson.toUtf8());
                if (imported.isObject()) {
                    QJsonObject merged = savedProfile();
                    const QJsonObject incoming = imported.object();
                    for (const QString& name : {QStringLiteral("appearance"), QStringLiteral("audio_engine"),
                                                QStringLiteral("services"), QStringLiteral("integrations")}) {
                        QJsonObject section = merged.value(name).toObject();
                        const QJsonObject remoteSection = incoming.value(name).toObject();
                        for (auto it = remoteSection.constBegin(); it != remoteSection.constEnd(); ++it) {
                            section.insert(it.key(), it.value());
                        }
                        merged.insert(name, section);
                    }
                    const QByteArray bytes = QJsonDocument(merged).toJson();
                    QDir().mkpath("config");
                    QSaveFile outF("config/settings.json");
                    ok = outF.open(QFile::WriteOnly) &&
                        outF.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
                        outF.write(bytes) == bytes.size() && outF.commit();
                } else {
                    ok = false;
                }
                if (ok) {
                    loadSettingsFromDisk();
                    m_settings.githubToken = token;
                    m_settings.githubGistId = gistId;
                    m_homePage->setNickname(m_settings.userNickname);
                    saveSettingsToDisk();
                    applyVisualCustomization();
                    onEq10BandUpdated();
                } else {
                    msg = "Медиатека загружена из Gist, но сохранить настройки локально не удалось";
                }
            }
            m_tabTrackCache.clear();
            if (dlg) dlg->setCloudSyncStatusText(msg, ok ? gistId : QString());
            if (m_onboarding) m_onboarding->cloudStatus(ok, msg);
            showStatusToast(msg);
        }, Qt::QueuedConnection);
    }).detach();
}

// ==================== ГЕНЕРАТОР ДИЗАЙН-СИСТЕМЫ MELODIA v3.1 (QSS) ====================

void MainWindow::applyVisualCustomization() {
    m_reduceMotion = QSettings("Melodia", "Melodia").value("interface/reduceMotion", false).toBool();
    UiMotion::setReduced(m_reduceMotion);
    if (m_reduceMotion) {
        for (auto* layer : findChildren<QWidget*>("motionButtonFeedback")) layer->hide();
        animatePageTransition();
        for (auto* animation : findChildren<QPropertyAnimation*>("wheelMotion")) animation->stop();
    }
    QApplication::setEffectEnabled(Qt::UI_FadeMenu, !m_reduceMotion);
    if (!m_settings.wallpaperPath.isEmpty() && QFile::exists(m_settings.wallpaperPath)) {
        m_wallpaperPixmap.load(m_settings.wallpaperPath);
    } else {
        m_wallpaperPixmap = QPixmap();
    }

    m_effectiveTextColor = ensureReadableTextColor(m_settings.bgColor, m_settings.textColor);
    QColor ac = m_settings.accentColor;
    QColor bg = m_settings.bgColor;
    QColor tx = m_effectiveTextColor;
    QColor acContrastTx = contrastColorForFill(ac);

    int panelAlpha = qBound(45, (m_settings.panelOpacity * 255) / 100, 248);
    int borderAlpha = qBound(0, (m_settings.borderOpacity * 255) / 100, 220);
    int dropdownAlpha = qBound(140, (qBound(55, m_settings.dropdownOpacity, 100) * 255) / 100, 255);
    QColor popupBg(
        qRound(bg.red() * 0.92 + ac.red() * 0.08),
        qRound(bg.green() * 0.92 + ac.green() * 0.08),
        qRound(bg.blue() * 0.92 + ac.blue() * 0.08)
    );
    QColor popupTx = ensureReadableTextColor(popupBg, tx);
    int r = qBound(6, m_settings.panelRadius, 26);
    int btnR = qBound(8, static_cast<int>(r * 0.72), 14);
    int baseFontPx = (m_settings.fontSizeMode == 0) ? 12 : ((m_settings.fontSizeMode == 2) ? 15 : 13);
    int baseFontPt = (m_settings.fontSizeMode == 0) ? 9 : ((m_settings.fontSizeMode == 2) ? 11 : 10);

    if (m_playBtnGlow) {
        double glowFactor = qBound(0.0, m_settings.glowIntensity / 100.0, 1.0);
        m_playBtnGlow->setEnabled(glowFactor > 0.02);
        m_playBtnGlow->setBlurRadius(16.0 * glowFactor);
        QColor glowCol = ac;
        glowCol.setAlpha(static_cast<int>(150 * glowFactor));
        m_playBtnGlow->setColor(glowCol);
    }

    if (m_navigationHighlight) {
        static_cast<NavigationHighlight*>(m_navigationHighlight)->setAppearance(ac, btnR);
        syncNavigationHighlight(false);
    }

    QFont appFont(m_settings.fontFamily, baseFontPt);
    qApp->setFont(appFont);
    auto appPalette = qApp->palette();
    appPalette.setColor(QPalette::Window, bg);
    appPalette.setColor(QPalette::Base, popupBg);
    appPalette.setColor(QPalette::Button, popupBg);
    appPalette.setColor(QPalette::WindowText, tx);
    appPalette.setColor(QPalette::Text, tx);
    appPalette.setColor(QPalette::ButtonText, tx);
    appPalette.setColor(QPalette::Highlight, ac);
    appPalette.setColor(QPalette::HighlightedText, acContrastTx);
    appPalette.setColor(QPalette::Link, ensureReadableTextColor(bg, ac));
    qApp->setPalette(appPalette);

    QString melodiaQss = QString(
        "* { font-family: \"%1\", \"Segoe UI Variable\", \"Segoe UI\", sans-serif; font-size: %18px; color: %2; outline: none; }\n"
        "QWidget#mainGlassPanel, QWidget#sideGlassPanel, QWidget#playerBottomDeck, "
        "QWidget#topGlassPanel, QWidget#waveQuickPanel, QWidget#rightEdgeControlBar { "
        "  background-color: rgba(%3, %4, %5, %6); "
        "  border: 1px solid rgba(%7, %8, %9, %19); "
        "  border-radius: %10px; "
        "}\n"
        "QWidget#topGlassPanel, QWidget#waveQuickPanel, QWidget#rightEdgeControlBar { border-color: transparent; }\n"
        "QWidget#mainGlassPanel { border-color: rgba(%7,%8,%9,%19); }\n"
        "QWidget#sideGlassPanel { background-color: rgba(%3,%4,%5,%6); }\n"
        "QWidget#playerBottomDeck { background-color: rgba(%3,%4,%5,%6); }\n"
        "QSplitter#workspaceSplitter::handle { "
        "  background-color: transparent; "
        "}\n"
        "QSplitter#workspaceSplitter::handle:hover { "
        "  background-color: rgba(%13, %14, %15, 85); "
        "  border-radius: 3px; "
        "}\n"
        "QPushButton#brandHeaderLabel { color: %2; background: transparent; border: 0; border-radius: 8px; font-size: 17px; font-weight: 700; padding: 2px 6px; }\n"
        "QPushButton#brandHeaderLabel:hover { background: rgba(%13,%14,%15,33); }\n"
        "QToolButton#homeHistoryCard, QToolButton#homeHistoryTrack { color: %2; border: 0; border-radius: 9px; background: rgba(127, 127, 127, 22); padding: 4px; }\n"
        "QToolButton#homeHistoryCard:hover, QToolButton#homeHistoryTrack:hover { background: rgba(%13,%14,%15,33); }\n"
        "QScrollArea#settingsScroll, QWidget#settingsViewport, QWidget#settingsScrollBody { background: transparent; }\n"
        "QScrollArea#homePage, QScrollArea#homeAlbums, QWidget#homeViewport, "
        "QWidget#homeBody, QWidget#homeAlbumBody { background: transparent; }\n"
        "QLabel#homeGreeting { color: %2; font-size: 33px; font-weight: 700; }\n"
        "QLabel#homeHeading { color: %2; font-size: 19px; font-weight: 700; }\n"
        "QWidget#onboardingFrame { background: %25; border: 1px solid rgba(%7,%8,%9,%19); border-radius: %10px; }\n"
        "QScrollArea#onboardingScroll, QWidget#onboardingBody, QWidget#onboardingViewport { background: transparent; }\n"
        "QLabel#onboardingTitle { font-size: 34px; font-weight: 700; }\n"
        "QLabel#onboardingCaption { font-size: 16px; color: rgba(%7,%8,%9,180); }\n"
        "QWidget#onboardingService { background: rgba(%7,%8,%9,13); border: 1px solid rgba(%7,%8,%9,28); border-radius: %10px; }\n"
        "QWidget#onboardingService:hover { background: rgba(%13,%14,%15,22); }\n"
        "QLabel#onboardingServiceMark { background: rgba(%13,%14,%15,26); border-radius: %12px; font-weight: 700; }\n"
        "QLabel#onboardingStep { border: 1px solid rgba(%13,%14,%15,150); border-radius: 5px; background: transparent; }\n"
        "QLabel#onboardingStep[active=true] { background: %11; }\n"
        "QPushButton#onboardingLanguage:checked { color: %16; background: %11; border-color: %26; }\n"
        "QPushButton#onboardingAvatar { padding: 0; border: 0; background: transparent; }\n"
        "QPushButton#onboardingAvatar:hover, QPushButton#onboardingAvatar:focus { background: rgba(%13,%14,%15,30); border-radius: 74px; }\n"
        "QWidget#onboardingFrame QPushButton#accentPrimaryBtn:disabled { background: rgba(%7,%8,%9,30); color: rgba(%7,%8,%9,135); }\n"
        "QLabel#mainSectionTitle { color: %2; font-size: 20px; font-weight: 700; }\n"
        "QLabel#sectionSubHeader { color: rgba(%7, %8, %9, 155); font-weight: 600; }\n"
        "QLabel#playbackStatusPill { "
        "  background: transparent; "
        "  border: none; "
        "  padding: 2px 6px; "
        "  font-size: 11.5px; "
        "  font-weight: 700; "
        "  color: %26; "
        "}\n"
        "QLabel#timeCounterLabel { "
        "  color: rgba(%7, %8, %9, 195); "
        "  font-size: 11px; "
        "  font-weight: 700; "
        "}\n"
        "QSlider#trackSeekSlider { "
        "  border: none; "
        "  background: transparent; "
        "}\n"
        "QSlider#trackSeekSlider::groove:horizontal { "
        "  height: 5px; "
        "  border-radius: 2.5px; "
        "  background: rgba(%7,%8,%9,48); "
        "  border: none; "
        "}\n"
        "QSlider#trackSeekSlider::sub-page:horizontal { "
        "  height: 5px; "
        "  border-radius: 2.5px; "
        "  background: %11; "
        "  border: none; "
        "}\n"
        "QSlider#trackSeekSlider::handle:horizontal { "
        "  width: 14px; "
        "  height: 14px; "
        "  margin: -4.5px 0; "
        "  border-radius: 7px; "
        "  background: %26; "
        "  border: 1px solid transparent; "
        "}\n"
        "QPushButton { "
        "  background-color: rgba(%7, %8, %9, 20); "
        "  border: 1px solid transparent; "
        "  border-radius: %12px; "
        "  padding: 6px 14px; "
        "  color: %2; "
        "  font-weight: 600; "
        "}\n"
        "QPushButton:hover { "
        "  background-color: rgba(%13, %14, %15, 55); "
        "  border: 1px solid transparent; "
        "}\n"
        "QPushButton#wavePillBtn, QPushButton[waveAction=\"true\"] { "
        "  background-color: rgba(%7, %8, %9, 18); "
        "  border: 1px solid transparent; "
        "  border-radius: %12px; "
        "  padding: 4px 12px; "
        "  font-size: 12px; "
        "  font-weight: 600; "
        "}\n"
        "QPushButton#wavePillBtn:hover, QPushButton[waveAction=\"true\"]:hover { "
        "  background-color: rgba(%13, %14, %15, 60); "
        "  border: 1px solid transparent; "
        "  color: %26; "
        "}\n"
        "QPushButton#iconOnlyBtn, QPushButton#modalCloseBtn { "
        "  background-color: transparent; "
        "  border: 1px solid transparent; "
        "  border-radius: 8px; "
        "  padding: 2px; "
        "}\n"
        "QPushButton#iconOnlyBtn:hover, QPushButton#modalCloseBtn:hover { "
        "  background-color: rgba(%13, %14, %15, 48); "
        "  border: 1px solid transparent; "
        "}\n"
        "QPushButton#serviceTabBtn:checked, QPushButton#mergeLibraryToggleBtn:checked { "
        "  background-color: transparent; "
        "  color: %26; "
        "  border: 1px solid transparent; "
        "  outline: none; "
        "  border-radius: %12px; "
        "  font-weight: 700; "
        "}\n"
        "QPushButton#accentPrimaryBtn { "
        "  background-color: %11; "
        "  color: %16; "
        "  border: 1px solid transparent; "
        "  border-radius: %12px; "
        "  padding: 6px 16px; "
        "  font-weight: 600; "
        "}\n"
        "QPushButton#accentPrimaryBtn:hover { background-color: %17; color: %27; }\n"
        "QPushButton#accentPrimaryBtn:pressed { background-color: %28; color: %29; }\n"
        "QPushButton#accentPrimaryBtn:disabled { background-color: rgba(%7,%8,%9,25); color: rgba(%7,%8,%9,135); }\n"
        "QWidget#inlineModalOverlay { background-color: rgba(0,0,0,105); }\n"
        "QWidget#inlineModalFrame { background-color: %25; border: 1px solid rgba(%7,%8,%9,%19); border-radius: %10px; }\n"
        "QPushButton#circularPlayPauseBtn { background: %11; border: 1px solid transparent; border-radius: 22px; padding: 0; }\n"
        "QPushButton#circularPlayPauseBtn:hover, QPushButton#circularPlayPauseBtn:focus { border-color: %16; }\n"
        "QPushButton#circularPlayPauseBtn:pressed { border-width: 2px; border-color: %16; }\n"
        "QPushButton#transportStepButton, QPushButton#serviceTabBtn, QPushButton#mergeLibraryToggleBtn, "
        "QPushButton#profileHeaderButton, QToolButton#playbackActions, QToolButton#advancedAppearanceToggle { "
        "background: transparent; border: 1px solid transparent; }\n"
        "QPushButton#transportStepButton { padding: 0; }\n"
        "QPushButton#profileHeaderButton { padding: 2px 6px; }\n"
        "QToolButton#playbackActions { font-size: 19px; border-radius: %12px; }\n"
        "QToolButton#playbackActions::menu-indicator { image: none; }\n"
        "QToolButton#advancedAppearanceToggle { padding: 6px 8px; border-radius: %12px; font-weight: 600; }\n"
        "QToolButton#advancedAppearanceToggle:hover, QToolButton#playbackActions:hover, QPushButton#profileHeaderButton:hover, "
        "QPushButton#transportStepButton:hover, QPushButton#serviceTabBtn:hover, QPushButton#mergeLibraryToggleBtn:hover { "
        "background-color: rgba(%13,%14,%15,35); }\n"
        "QToolButton#advancedAppearanceToggle:focus, QToolButton#playbackActions:focus { border: 1px solid %26; }\n"
        "QToolButton#edgeBarBtn, QToolButton#edgeConsoleBtn, QToolButton#edgeGearBtn, "
        "QToolButton#edgeCloseBtn, QToolButton#trackActionBtn { "
        "  background-color: transparent; "
        "  border: none; "
        "  border-radius: %12px; "
        "  padding: 0px; "
        "}\n"
        "QToolButton#edgeBarBtn:hover, QToolButton#edgeBarBtn:checked, "
        "QToolButton#edgeConsoleBtn:hover, QToolButton#edgeConsoleBtn:checked, "
        "QToolButton#edgeGearBtn:hover, QToolButton#trackActionBtn:hover, "
        "QToolButton#trackActionBtn:checked { "
        "  background-color: rgba(%13, %14, %15, 52); "
        "  border: none; "
        "}\n"
        "QToolButton#edgeCloseBtn:hover { "
        "  background-color: rgba(255, 107, 107, 175); "
        "  border: none; "
        "}\n"
        "QLineEdit#minimalSearchInput, QLineEdit { "
        "  background-color: rgba(%7, %8, %9, 22); "
        "  border: 1px solid rgba(%7, %8, %9, 30); "
        "  border-radius: %12px; "
        "  padding: 6px 12px; "
        "  color: %2; "
        "}\n"
        "QComboBox { "
        "  background-color: rgba(%7, %8, %9, 22); "
        "  border: 1px solid rgba(%7, %8, %9, 30); "
        "  border-radius: %12px; "
        "  padding: 6px 28px 6px 12px; "
        "  color: %2; "
        "}\n"
        "QComboBox::drop-down { "
        "  subcontrol-origin: padding; "
        "  subcontrol-position: top right; "
        "  width: 24px; "
        "  border-left: none; "
        "}\n"
        "QFrame#melodiaComboPopup { background: transparent; border: 0; }\n"
        "QComboBox QAbstractItemView { "
        "  background-color: rgba(%20, %21, %22, %23); "
        "  border: 1px solid rgba(%13, %14, %15, %19); "
        "  border-radius: 8px; "
        "  padding: 4px; "
        "  color: %24; "
        "  selection-background-color: %11; "
        "  selection-color: %16; "
        "  outline: none; "
        "}\n"
        "QComboBox QAbstractItemView::item { "
        "  min-height: 23px; "
        "  padding: 3px 9px; "
        "  border-radius: 6px; "
        "  color: %24; "
        "}\n"
        "QComboBox QAbstractItemView::item:hover:!selected { background: rgba(%13,%14,%15,38); color: %24; }\n"
        "QComboBox QAbstractItemView::item:selected { "
        "  background-color: %11; "
        "  color: %16; "
        "  font-weight: 700; "
        "}\n"
        "QLineEdit:focus, QComboBox:focus, QPushButton:focus, QToolButton:focus, "
        "QPushButton#serviceTabBtn:focus, QPushButton#mergeLibraryToggleBtn:focus { border: 1px solid %11; }\n"
        "QPushButton:disabled, QToolButton:disabled, QLineEdit:disabled, QComboBox:disabled, QCheckBox:disabled { color: rgba(%7, %8, %9, 125); }\n"
        "QToolButton#libraryMenuButton { background: rgba(%7,%8,%9,20); border: 1px solid rgba(%7,%8,%9,30); "
        "border-radius: %12px; padding: 6px 12px; }\n"
        "QToolButton#libraryMenuButton:hover { background: rgba(%13,%14,%15,46); }\n"
        "QListWidget { background: transparent; border: none; outline: none; }\n"
        "QListWidget#playlistSidebarWidget::item { "
        "  padding: 8px 8px; "
        "  border: 1px solid transparent; "
        "  border-radius: %12px; "
        "  color: rgba(%7, %8, %9, 205); "
        "  outline: none; "
        "}\n"
        "QListWidget#playlistSidebarWidget::item:hover { "
        "  background-color: rgba(255, 255, 255, 0.08); "
        "  border: 1px solid rgba(255, 255, 255, 0.12); "
        "  color: %2; "
        "}\n"
        "QListWidget#playlistSidebarWidget::item:selected, "
        "QListWidget#playlistSidebarWidget::item:selected:active, "
        "QListWidget#playlistSidebarWidget::item:selected:!active, "
        "QListWidget#playlistSidebarWidget::item:focus { "
        "  background-color: rgba(255, 255, 255, 0.12); "
        "  border: 1px solid rgba(255, 255, 255, 0.12); "
        "  color: %26; "
        "  font-weight: 700; "
        "  outline: none; "
        "}\n"
        "QListWidget#mainTrackListWidget::item, QListWidget#playlistBrowserList::item { padding: 2px 0px; border-radius: %12px; }\n"
        "QListWidget#mainTrackListWidget::item:selected, QListWidget#playlistBrowserList::item:selected { background: transparent; }\n"
        "QWidget#trackRowCard { background-color: transparent; border-radius: %12px; }\n"
        "QLabel#trackRowSub { color: rgba(%7,%8,%9,176); }\n"
        "QLabel#trackRowSource { color: rgba(%7,%8,%9,198); background: rgba(%7,%8,%9,19); "
        "border-radius: 6px; padding: 3px 7px; font-weight: 500; }\n"
        "QWidget#playlistTile { background-color: rgba(%7,%8,%9,11); border-radius: %12px; }\n"
        "QWidget#playlistTile:hover { background-color: rgba(%7,%8,%9,27); }\n"
        "QWidget#trackRowCard:hover { background-color: rgba(%7, %8, %9, 20); }\n"
        "QLabel#nowPlayingLabel { color: %2; font-weight: 700; }\n"
        "QLabel#nowPlayingSubLabel { color: rgba(%7, %8, %9, 165); font-size: 11px; }\n"
        "QSlider::groove:horizontal { "
        "  height: 4px; "
        "  border-radius: 2px; "
        "  background: rgba(%7, %8, %9, 45); "
        "}\n"
        "QSlider::sub-page:horizontal { "
        "  height: 4px; "
        "  border-radius: 2px; "
        "  background: %11; "
        "}\n"
        "QSlider::handle:horizontal { "
        "  width: 13px; "
        "  height: 13px; "
        "  margin: -4.5px 0; "
        "  border-radius: 6.5px; "
        "  background: %2; "
        "  border: 2px solid %11; "
        "}\n"
        "QSlider::groove:vertical { "
        "  width: 5px; "
        "  border-radius: 2px; "
        "  background: rgba(%7, %8, %9, 45); "
        "}\n"
        "QSlider::add-page:vertical { "
        "  width: 5px; "
        "  border-radius: 2px; "
        "  background: %11; "
        "}\n"
        "QSlider::handle:vertical { "
        "  height: 13px; "
        "  width: 13px; "
        "  margin: 0 -4px; "
        "  border-radius: 6.5px; "
        "  background: %2; "
        "  border: 2px solid %11; "
        "}\n"
        "QLabel#floatingToast { "
        "  background-color: rgba(%3, %4, %5, 242); "
        "  border: 1px solid %11; "
        "  border-radius: %12px; "
        "  color: %2; "
        "  font-weight: 600; "
        "  padding: 8px 16px; "
        "}\n"
        "QWidget#debugConsoleCard { "
        "  background-color: rgba(%3, %4, %5, 246); "
        "  border: 1px solid %11; "
        "  border-radius: %10px; "
        "}\n"
        "QPlainTextEdit#debugConsoleOutput { "
        "  background-color: rgba(10, 10, 16, 175); "
        "  border: 1px solid rgba(%7, %8, %9, 28); "
        "  border-radius: 8px; "
        "  font-family: \"Consolas\", monospace; "
        "  font-size: 11px; "
        "  color: %2; "
        "}\n"
        "QMenu { "
        "  background-color: rgba(%20, %21, %22, %23); "
        "  border: 1px solid rgba(%13, %14, %15, %19); "
        "  border-radius: 8px; "
        "  padding: 6px; "
        "}\n"
        "QMenu::item { padding: 7px 14px; border-radius: 7px; color: %24; }\n"
        "QMenu::item:selected { background-color: %11; color: %16; font-weight: 700; }\n"
        "QWidget#settingsModalCard { "
        "  background-color: rgba(%3, %4, %5, 246); "
        "  border: 1px solid rgba(%7, %8, %9, %19); "
        "  border-radius: %10px; "
        "}\n"
        "QLabel#modalTitleLabel { color: %26; font-size: 16px; font-weight: 700; }\n"
        "QLabel#modalHintLabel { color: rgba(%7, %8, %9, 150); font-size: 12px; }\n"
        "QGroupBox { "
        "  background-color: rgba(%7, %8, %9, 14); "
        "  border: 1px solid rgba(%7, %8, %9, 26); "
        "  border-radius: %12px; "
        "  margin-top: 10px; "
        "  padding: 12px; "
        "  font-weight: 700; "
        "  color: %26; "
        "}\n"
        "QTabWidget::pane { "
        "  border: 1px solid rgba(%7, %8, %9, 25); "
        "  border-radius: %12px; "
        "  background-color: transparent; "
        "}\n"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; }\n"
        "QWidget#catalogProfile { padding: 2px; border-radius: %12px; background: rgba(%7,%8,%9,18); }\n"
        "QLabel#soloistStatus { padding: 5px 8px; border-radius: %12px; background: rgba(%7,%8,%9,15); }\n"
        "QLabel#soloistStatus[authorized=\"true\"] { color: %26; background: rgba(%13,%14,%15,26); }\n"
        "QPushButton#settingsLink { background: transparent; color: %2; text-decoration: underline; "
        "border: 1px solid transparent; padding: 3px 4px; font-weight: 400; }\n"
        "QPushButton#settingsLink:hover { color: %26; }\n"
        "QPushButton#settingsLink:focus { border-color: %26; }\n"
        "QTabBar::tab { "
        "  background-color: rgba(%7, %8, %9, 18); "
        "  color: %2; "
        "  padding: 8px 14px; "
        "  margin-right: 4px; "
        "  border-top-left-radius: 10px; "
        "  border-top-right-radius: 10px; "
        "}\n"
        "QTabBar::tab:selected { "
        "  background-color: %11; "
        "  color: %16; "
        "  font-weight: 700; "
        "}\n"
        "QWidget#settingsCategoryRail, QWidget#settingsPluginRow { background: rgba(%7,%8,%9,13); border-radius: %10px; }\n"
        "QPushButton#settingsCategory { background: transparent; padding: 9px 10px; text-align: left; font-weight: 500; "
        "border: 1px solid transparent; }\n"
        "QPushButton#settingsCategory:hover { background: rgba(%7,%8,%9,20); }\n"
        "QPushButton#settingsCategory:checked { background: rgba(%13,%14,%15,41); color: %2; font-weight: 700; }\n"
        "QPushButton#settingsCategory:focus { border-color: %26; }\n"
        "QLabel#settingsPluginName, QLabel#eqBandValue { font-weight: 700; }\n"
        "QLabel#eqBandFrequency { color: rgba(%7,%8,%9,174); }\n"
        "QTabWidget#settingsTabs::pane { border: 0; }\n"
        "QTabWidget#settingsTabs QTabBar::tab { background: transparent; border-radius: %12px; "
        "border: 1px solid transparent; padding: 7px 10px; }\n"
        "QTabWidget#settingsTabs QTabBar::tab:hover { background: rgba(%7,%8,%9,20); }\n"
        "QTabWidget#settingsTabs QTabBar::tab:selected { background: %11; color: %16; }\n"
        "QTabWidget#settingsTabs QTabBar::tab:focus { border-color: %26; }\n"
        "QWidget#settingsScrollBody QGroupBox { background: rgba(%7,%8,%9,13); border: 0; padding: 13px; }\n"
        "QWidget#settingsScrollBody QGroupBox::title { color: %2; }\n"
        "QToolButton#homeHistoryCard:focus, QToolButton#homeHistoryTrack:focus { border: 1px solid %26; }\n"
        "QCheckBox { spacing: 8px; border: 1px solid transparent; border-radius: 5px; }\n"
        "QCheckBox::indicator { width: 16px; height: 16px; border-radius: 4px; "
        "border: 1px solid rgba(%7,%8,%9,155); background: rgba(%7,%8,%9,18); }\n"
        "QCheckBox::indicator:checked { image: url(assets/icons/check.svg); "
        "background: #242424; border-color: %26; }\n"
        "QCheckBox::indicator:hover { border-color: %26; }\n"
        "QSlider::handle:horizontal:hover, QSlider::handle:vertical:hover { border-color: %26; }\n"
        "QCheckBox:focus, QSlider:focus, QSlider#trackSeekSlider:focus { border: 1px solid %26; border-radius: 5px; }\n"
        "QMenu, QToolTip { color: %24; background: %25; border: 1px solid rgba(%7,%8,%9,%19); "
        "border-radius: %12px; padding: 5px; }\n"
        "QMenu::item { padding: 6px 12px; border-radius: 5px; }\n"
        "QMenu::item:selected { background: %11; color: %16; }\n"
        "QMenu::item:disabled { color: rgba(%7,%8,%9,130); }\n"
        "QScrollBar:vertical { width: 6px; background: transparent; }\n"
        "QScrollBar:horizontal { height: 6px; background: transparent; }\n"
        "QScrollBar::handle:horizontal { background: rgba(%13, %14, %15, 120); border-radius: 3px; min-width: 24px; }\n"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }\n"
        "QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }\n"
        "QScrollBar::handle:hover { background: rgba(%13, %14, %15, 180); }\n"
        "QScrollBar::handle:vertical { background: rgba(%13, %14, %15, 120); border-radius: 3px; min-height: 24px; }\n"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }\n"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }\n"
        "QMenu::separator { height: 1px; background: rgba(%7,%8,%9,35); margin: 4px 8px; }\n"
    )
    .arg(m_settings.fontFamily)
    .arg(tx.name())
    .arg(bg.red()).arg(bg.green()).arg(bg.blue()).arg(panelAlpha)
    .arg(tx.red()).arg(tx.green()).arg(tx.blue())
    .arg(r)
    .arg(ac.name())
    .arg(btnR)
    .arg(ac.red()).arg(ac.green()).arg(ac.blue())
    .arg(acContrastTx.name())
    .arg(ac.lighter(112).name())
    .arg(baseFontPx)
    .arg(borderAlpha)
    .arg(popupBg.red()).arg(popupBg.green()).arg(popupBg.blue()).arg(dropdownAlpha)
    .arg(popupTx.name())
    .arg(bg.name())
    .arg(ensureReadableTextColor(bg, ac).name())
    .arg(contrastColorForFill(ac.lighter(112)).name())
    .arg(ac.darker(125).name())
    .arg(contrastColorForFill(ac.darker(125)).name());

    setUpdatesEnabled(false);
    qApp->setStyleSheet(melodiaQss);
    for (auto* button : findChildren<QAbstractButton*>()) {
        const auto path = button->property("paletteIcon").toString();
        if (!path.isEmpty()) button->setIcon(paletteIcon(path, tx));
    }
    for (auto* action : m_searchEdit->actions()) {
        const auto path = action->property("paletteIcon").toString();
        if (!path.isEmpty()) action->setIcon(paletteIcon(path, tx));
    }
    for (int i = 0; i < m_catalogItems->count(); ++i) {
        auto* item = m_catalogItems->item(i);
        if (item->data(Qt::UserRole + 1).toBool()) item->setIcon(paletteIcon("assets/icons/playlists.svg", tx));
    }
    if (m_homePage) m_homePage->setIconColor(tx);
    if (!m_currentTrack.likedSp && !m_currentTrack.likedYm)
        m_deckHeartBtn->setIcon(paletteIcon("assets/icons/heart_outline.svg", tx));
    updateRepeatButtonVisual();
    applyWin11DwmAttributes();
    updateTopProfileBadge();
    updateActiveTrackVisuals();
    setUpdatesEnabled(true);
    update();
}

void MainWindow::onEqUpdated(int bass, int mid, int treble) {
    audio_set_eq(bass / 100.0f, mid / 100.0f, treble / 100.0f);
}

void MainWindow::onEq10BandUpdated() {
    if (m_settings.eqBandsDb.size() != 10) return;
    float bands[10];
    for (int i = 0; i < 10; ++i) {
        bands[i] = static_cast<float>(m_settings.eqBandsDb[i]);
    }
    audio_set_eq_10band(bands, static_cast<float>(m_settings.eqPreampDb));
}

void MainWindow::onYandexAuth(const QString& token) {
    saveSettingsToDisk();
    std::thread([this, token]() {
        QString qstatus;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            std::string status = m_pyServiceManager.attr("connect_yandex")(token.toStdString()).cast<std::string>();
            qstatus = QString::fromStdString(status);
        } catch (const std::exception& e) {
            qstatus = QString("Ошибка Яндекс OAuth: %1").arg(e.what());
        }
        QMetaObject::invokeMethod(this, [this, qstatus, token]() {
            m_settingsView->setAuthStatusText(qstatus);
            showStatusToast(qstatus);
            const bool authorized = qstatus.startsWith("Подключено");
            if (m_onboarding) m_onboarding->yandexStatus(authorized);
            if (authorized) {
                m_settings.yandexToken = token;
                saveSettingsToDisk();
                m_tabTrackCache.clear();
                refreshSidebarPlaylistsAsync();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onYandexBrowserLogin() {
    std::thread([this]() {
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                m_pyServiceManager.attr("open_yandex_login_browser")();
            }
        } catch (...) {}
    }).detach();
}

void MainWindow::onSpotifySyncRequested() {
    syncServiceLibrary("Spotify");
}

void MainWindow::onYandexSyncRequested() {
    syncServiceLibrary("Yandex");
}

void MainWindow::syncServiceLibrary(const QString& service) {
    if (m_syncingLibraries.contains(service)) return;
    m_syncingLibraries.insert(service);
    const auto name = service == "Spotify" ? QString("Spotify") : QString("Яндекс Музыки");
    const auto pending = QString(MainWindow::tr("Обновление медиатеки %1…")).arg(name);
    m_settingsView->setAuthStatusText(pending);
    showStatusToast(pending);
    std::thread([this, service, name]() {
        bool ok = false;
        bool authRequired = false;
        QString msg = QString("Ошибка синхронизации %1").arg(name);
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                const auto method = service == "Spotify" ? "sync_spotify_library_full" : "sync_yandex_library";
                py::dict res;
                if (service == "Yandex") {
                    auto progress = py::cpp_function([this](int done, int total) {
                        QMetaObject::invokeMethod(this, [this, done, total] {
                            m_settingsView->setAuthStatusText(MainWindow::tr("Яндекс Музыка — загружено %1 из %2").arg(done).arg(total));
                        }, Qt::QueuedConnection);
                    });
                    res = m_pyServiceManager.attr(method)(progress);
                } else {
                    res = m_pyServiceManager.attr(method)();
                }
                ok = res.contains("ok") ? res["ok"].cast<bool>() : false;
                authRequired = res.contains("auth_required") && res["auth_required"].cast<bool>();
                if (res.contains("message")) {
                    msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
                }
            }
        } catch (const std::exception& e) {
            msg = QString("Ошибка синхронизации %1").arg(name);
        }

        QMetaObject::invokeMethod(this, [this, ok, authRequired, msg, service]() {
            m_syncingLibraries.remove(service);
            m_settingsView->setAuthStatusText(msg);
            showStatusToast(msg);
            if (authRequired) authorizeSpotifyCatalog();
            if (ok) {
                m_tabTrackCache.clear();
                refreshSidebarPlaylistsAsync();
                if (m_centerStack->currentIndex() == 0 && !m_isRemoteSearchActive &&
                    (m_activeService == service || m_isMergedLibrary)) {
                    loadServiceData(m_isMergedLibrary ? "Merged" : service, m_activePlaylistId, true);
                }
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::authorizeSpotifyCatalog() {
    bool accepted = false;
    const auto clientId = ModalPanel::getText(
        this, "Spotify Web API",
        tr("Введите Client ID приложения Spotify Developer Dashboard для поиска и синхронизации.\n"
           "Добавьте этому приложению Redirect URI http://127.0.0.1:8888/callback."),
        QLineEdit::Normal, m_settings.spotifyClientId, &accepted).trimmed();
    if (!accepted || clientId.isEmpty()) return;

    m_syncingLibraries.insert("Spotify");
    m_settingsView->setAuthStatusText(tr("Завершите вход в Spotify в браузере…"));
    const auto secret = clientId == m_settings.spotifyClientId ? m_settings.spotifyClientSecret : QString();
    std::thread([this, clientId, secret]() {
        QString message = "Не удалось подключить Spotify Web API";
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                message = QString::fromStdString(m_pyServiceManager.attr("connect_spotify")(
                    clientId.toStdString(), secret.toStdString()).cast<std::string>());
            }
        } catch (const std::exception&) {}
        QMetaObject::invokeMethod(this, [this, clientId, secret, message]() {
            m_syncingLibraries.remove("Spotify");
            if (message.startsWith("Подключено")) {
                m_settings.spotifyClientId = clientId;
                m_settings.spotifyClientSecret = secret;
                saveSettingsToDisk();
                m_tabTrackCache.clear();
                refreshSidebarPlaylistsAsync();
            }
            m_settingsView->setAuthStatusText(message);
            showStatusToast(message);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onGithubCheckRequested(const QString& token) {
    SettingsDialog* dlg = m_settingsView;
    m_settings.githubToken = token.trimmed();
    saveSettingsToDisk();

    std::thread([this, token, dlg]() {
        QString msg = "Не удалось выполнить проверку GitHub";
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager && py::hasattr(m_pyServiceManager, "check_github_connection")) {
                py::dict res = m_pyServiceManager.attr("check_github_connection")(token.toStdString());
                if (res.contains("message")) {
                    msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
                }
            }
        } catch (const std::exception& e) {
            msg = QString("Ошибка диагностики GitHub: %1").arg(e.what());
        }
        QMetaObject::invokeMethod(this, [this, dlg, msg]() {
            appendDebugLog("[GitHubDiag] " + msg);
            if (dlg) dlg->setCloudSyncStatusText(msg);
            showStatusToast(msg);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onDiscordConfigUpdated(bool enabled, const QString& clientId) {
    m_settings.discordRpcEnabled = enabled;
    m_settings.discordClientId = clientId.trimmed();
    saveSettingsToDisk();

    TrackItemData current = m_currentTrack;
    bool hasTrack = m_hasCurrentTrack;
    bool paused = m_isPaused;
    QString nickname = m_settings.userNickname;
    QString statusText = m_settings.userStatusText;

    std::thread([this, enabled, clientId, nickname, statusText, hasTrack, current, paused]() {
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            m_pyServiceManager.attr("configure_discord")(
                enabled,
                clientId.toStdString(),
                nickname.toStdString(),
                statusText.toStdString(),
                ""
            );
            if (enabled && hasTrack) {
                m_pyServiceManager.attr("update_discord_presence")(
                    current.title.toStdString(),
                    current.artist.toStdString(),
                    current.service.toStdString(),
                    paused,
                    current.coverUrl.toStdString()
                );
            }
        } catch (const std::exception& e) {
            qWarning("Ошибка обновления Discord RPC: %s", e.what());
        }
        QMetaObject::invokeMethod(this, [this, enabled, clientId]() {
            showStatusToast(
                enabled
                    ? QString("Discord RPC обновлен (ID: %1)").arg(clientId)
                    : "Discord Rich Presence отключен"
            );
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::animateWindowFadeOutAndRun(const std::function<void()>& afterFadeAction) {
    if (m_reduceMotion) {
        if (afterFadeAction) afterFadeAction();
        return;
    }
    if (m_isWindowFading) {
        return;
    }
    m_isWindowFading = true;

    if (m_windowFadeAnim) {
        m_windowFadeAnim->stop();
        m_windowFadeAnim->deleteLater();
        m_windowFadeAnim = nullptr;
    }

    m_windowFadeAnim = new QPropertyAnimation(this, "windowOpacity", this);
    m_windowFadeAnim->setDuration(195);
    m_windowFadeAnim->setStartValue(windowOpacity());
    m_windowFadeAnim->setEndValue(0.0);
    m_windowFadeAnim->setEasingCurve(QEasingCurve::InOutCubic);

    connect(m_windowFadeAnim, &QPropertyAnimation::finished, this, [this, afterFadeAction]() {
        m_isWindowFading = false;
        if (m_windowFadeAnim) {
            m_windowFadeAnim->deleteLater();
            m_windowFadeAnim = nullptr;
        }
        if (afterFadeAction) {
            afterFadeAction();
        }
    });

    m_windowFadeAnim->start();
}

void MainWindow::onRestoreFromTrayOrTaskbar() {
    if (m_windowFadeAnim) {
        m_windowFadeAnim->stop();
        m_windowFadeAnim->deleteLater();
        m_windowFadeAnim = nullptr;
    }
    m_isWindowFading = false;
    setWindowOpacity(0.0);
    if (isMinimized()) {
        showNormal();
    } else if (!isVisible()) {
        show();
    }
    raise();
    activateWindow();

    m_windowFadeAnim = new QPropertyAnimation(this, "windowOpacity", this);
    m_windowFadeAnim->setDuration(195);
    m_windowFadeAnim->setStartValue(0.0);
    m_windowFadeAnim->setEndValue(1.0);
    m_windowFadeAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_windowFadeAnim, &QPropertyAnimation::finished, this, [this]() {
        if (m_windowFadeAnim) {
            m_windowFadeAnim->deleteLater();
            m_windowFadeAnim = nullptr;
        }
        setWindowOpacity(1.0);
    });
    m_windowFadeAnim->start();
}

void MainWindow::onMinimizeToTaskbar() {
    animateWindowFadeOutAndRun([this]() {
        showMinimized();
        setWindowOpacity(1.0);
    });
}

void MainWindow::onMinimizeToTray() {
    animateWindowFadeOutAndRun([this]() {
        hide();
        setWindowOpacity(1.0);
        if (m_settings.trayNotifications && m_trayIcon) {
            m_trayIcon->showMessage(
                "Melodia свернута в трей",
                "Фоновое воспроизведение и Discord Rich Presence активны.",
                QSystemTrayIcon::Information,
                2000
            );
        }
    });
}

void MainWindow::onToggleMaximize() {
    if (isMaximized()) showNormal();
    else showMaximized();
}

void MainWindow::showEvent(QShowEvent* event) {
    if (!m_windowFadeAnim) {
        m_isWindowFading = false;
        setWindowOpacity(1.0);
    }
    if (!m_windowShownOnce) {
        m_windowShownOnce = true;
        if (!isMaximized() && !isFullScreen() &&
            (width() != m_settings.windowWidth || height() != m_settings.windowHeight)) {
            applyTargetWindowSize(m_settings.windowWidth, m_settings.windowHeight, false);
        }
        logWindowGeometryDiagnostics("FirstShow", m_settings.windowWidth, m_settings.windowHeight);
    }
    QMainWindow::showEvent(event);
}

void MainWindow::changeEvent(QEvent* event) {
    if (event->type() == QEvent::WindowStateChange) {
        if (!isMinimized() && !m_windowFadeAnim && windowOpacity() < 0.99) {
            setWindowOpacity(1.0);
        }
    }
    QMainWindow::changeEvent(event);
}

void MainWindow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);

    QRectF r = rect().adjusted(1, 1, -1, -1);

    if (!m_settings.transparentWindowBg && m_settings.windowOpacity > 0) {
        int winAlpha = qBound(0, (m_settings.windowOpacity * 255) / 100, 255);
        QColor baseBg = m_settings.bgColor;
        baseBg.setAlpha(winAlpha);
        p.setBrush(baseBg);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(r, 14, 14);

        if (!m_wallpaperPixmap.isNull()) {
            p.save();
            QPainterPath clipPath;
            clipPath.addRoundedRect(r, 14, 14);
            p.setClipPath(clipPath);
            p.setOpacity(m_settings.windowOpacity / 100.0);

            QPixmap scaled = m_wallpaperPixmap.scaled(
                size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation
            );
            int x = (width() - scaled.width()) / 2;
            int y = (height() - scaled.height()) / 2;
            p.drawPixmap(x, y, scaled);

            int veilAlpha = qBound(0, (m_settings.vignetteIntensity * 255) / 100, 235);
            QColor veilColor = m_settings.bgColor;
            veilColor.setAlpha(veilAlpha);
            p.fillRect(rect(), veilColor);
            p.restore();
        } else if (m_settings.vignetteIntensity > 0) {
            QRadialGradient vignette(r.center(), qMax(r.width(), r.height()) * 0.65);
            int edgeAlpha = (m_settings.vignetteIntensity * 190) / 100;
            vignette.setColorAt(0.0, QColor(0, 0, 0, 0));
            vignette.setColorAt(1.0, QColor(0, 0, 0, edgeAlpha));
            p.setBrush(vignette);
            p.setPen(Qt::NoPen);
            p.drawRoundedRect(r, 14, 14);
        }
    }

    QColor borderCol = m_settings.accentColor;
    borderCol.setAlpha(m_settings.transparentWindowBg ? 75 : 110);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(borderCol, 1.0));
    p.drawRoundedRect(r, 14, 14);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    if (auto* bar = m_topGlassBar ? qobject_cast<QBoxLayout*>(m_topGlassBar->layout()) : nullptr;
        bar && bar->count() == 2) {
        const int rowMinimum = bar->itemAt(0)->minimumSize().width() + bar->itemAt(1)->minimumSize().width()
            + bar->contentsMargins().left() + bar->contentsMargins().right() + bar->spacing();
        const auto direction = width() < rowMinimum + 78
            ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (bar->direction() != direction) bar->setDirection(direction);
    }
    if (m_windowShownOnce && !m_applyingWindowSize && !isMaximized() && !isFullScreen() && !isMinimized()) {
        m_settings.windowWidth = width();
        m_settings.windowHeight = height();
        if (m_settingsView) {
            m_settingsView->syncResolutionComboFromSettings();
        }
    }

    if (m_toastLabel && m_toastLabel->isVisible()) {
        positionToastLabel();
    }
    if (m_debugConsolePanel && m_debugConsolePanel->isVisible()) {
        int panelW = qBound(340, width() - 90, 580);
        int panelH = qBound(150, height() - 180, 240);
        m_debugConsolePanel->setFixedSize(panelW, panelH);
        int x = width() - m_debugConsolePanel->width() - 66;
        int y = height() - m_debugConsolePanel->height() - 134;
        m_debugConsolePanel->move(qMax(16, x), qMax(64, y));
    }

}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!m_forceQuit && m_settings.closeToTray && m_trayIcon && m_trayIcon->isVisible()) {
        event->ignore();
        onMinimizeToTray();
        return;
    }

    if (windowOpacity() > 0.05 && !m_isWindowFading) {
        event->ignore();
        saveSettingsToDisk();
        animateWindowFadeOutAndRun([this]() {
            m_forceQuit = true;
            qApp->quit();
        });
        return;
    }

    saveSettingsToDisk();
    event->accept();
}

void MainWindow::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        QWidget* clickedChild = childAt(event->position().toPoint());
        bool isInteractiveControl = clickedChild && (
            qobject_cast<QAbstractButton*>(clickedChild) ||
            qobject_cast<QSlider*>(clickedChild) ||
            qobject_cast<QLineEdit*>(clickedChild) ||
            qobject_cast<QComboBox*>(clickedChild) ||
            qobject_cast<QListWidget*>(clickedChild) ||
            qobject_cast<QSplitterHandle*>(clickedChild) ||
            qobject_cast<TrackRowWidget*>(clickedChild)
        );
        if (!isInteractiveControl) {
            if (windowHandle() && windowHandle()->startSystemMove()) {
                event->accept();
                return;
            }
            m_dragging = true;
            m_dragOffset = event->globalPosition().toPoint() - frameGeometry().topLeft();
            event->accept();
            return;
        }
    }
    QMainWindow::mousePressEvent(event);
}

void MainWindow::mouseMoveEvent(QMouseEvent* event) {
    if (m_dragging && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - m_dragOffset);
        event->accept();
        return;
    }
    QMainWindow::mouseMoveEvent(event);
}

void MainWindow::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_dragging = false;
    }
    QMainWindow::mouseReleaseEvent(event);
}

void MainWindow::saveSettingsToDisk() {
    QJsonObject root;
    QJsonObject app;
    app["preset_name"] = m_settings.presetName;
    app["theme"] = m_settings.themePath;
    app["bg_color"] = m_settings.bgColor.name();
    app["text_color"] = m_settings.textColor.name();
    app["accent_color"] = m_settings.accentColor.name();
    app["panel_opacity"] = m_settings.panelOpacity;
    app["panel_radius"] = m_settings.panelRadius;
    app["font_family"] = m_settings.fontFamily;
    app["wallpaper_path"] = m_settings.wallpaperPath;
    app["window_opacity"] = m_settings.windowOpacity;
    app["transparent_window_bg"] = m_settings.transparentWindowBg;
    app["show_playlist_covers"] = m_settings.showPlaylistCovers;
    app["startup_tab"] = m_settings.startupTab;
    app["last_active_tab"] = m_settings.lastActiveTab;
    app["window_width"] = m_settings.windowWidth;
    app["window_height"] = m_settings.windowHeight;
    app["vignette_intensity"] = m_settings.vignetteIntensity;
    app["glow_intensity"] = m_settings.glowIntensity;
    app["border_opacity"] = m_settings.borderOpacity;
    app["dropdown_opacity"] = m_settings.dropdownOpacity;
    app["font_size_mode"] = m_settings.fontSizeMode;
    root["appearance"] = app;

    QJsonObject audioObj;
    audioObj["backend"] = "WASAPI_x64";
    audioObj["volume"] = m_settings.volume;
    audioObj["repeat_mode"] = m_settings.repeatMode;
    audioObj["shuffle_enabled"] = m_settings.shuffleEnabled;
    audioObj["eq_preset"] = m_settings.eqPresetName;
    audioObj["eq_preamp_db"] = m_settings.eqPreampDb;

    QJsonArray bandsArr;
    for (int v : m_settings.eqBandsDb) bandsArr.append(v);
    audioObj["eq_bands_db"] = bandsArr;

    QJsonObject customPresetsObj;
    for (auto it = m_settings.customEqPresets.constBegin(); it != m_settings.customEqPresets.constEnd(); ++it) {
        QJsonArray arr;
        for (int v : it.value()) arr.append(v);
        customPresetsObj[it.key()] = arr;
    }
    audioObj["custom_eq_presets"] = customPresetsObj;
    root["audio_engine"] = audioObj;

    QJsonObject srv;
    srv["yandex_token"] = m_settings.yandexToken;
    srv["spotify_client_id"] = m_settings.spotifyClientId;
    srv["spotify_client_secret"] = m_settings.spotifyClientSecret;
    srv["spotify_redirect_uri"] = m_settings.spotifyRedirectUri;
    srv["direct_stream_resolver"] = m_settings.directStreamResolver;
    root["services"] = srv;

    QJsonObject integ;
    integ["user_nickname"] = m_settings.userNickname;
    integ["user_status_text"] = m_settings.userStatusText;
    integ["user_avatar_path"] = m_settings.userAvatarPath;
    integ["discord_rpc_enabled"] = m_settings.discordRpcEnabled;
    integ["discord_client_id"] = m_settings.discordClientId;
    integ["auto_start_system"] = m_settings.autoStartSystem;
    integ["close_to_tray"] = m_settings.closeToTray;
    integ["tray_notifications"] = m_settings.trayNotifications;
    integ["download_folder"] = m_settings.downloadFolder;
    integ["github_token"] = m_settings.githubToken;
    integ["github_gist_id"] = m_settings.githubGistId;
    QJsonArray disPlArr;
    for (const QString& dp : m_settings.disabledPlugins) disPlArr.append(dp);
    integ["disabled_plugins"] = disPlArr;
    root["integrations"] = integ;

    const QByteArray jsonBytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QDir().mkpath("config");
    QSaveFile file("config/settings.json");
    if (file.open(QFile::WriteOnly) &&
        file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
        file.write(jsonBytes) == jsonBytes.size()) {
        file.commit();
    }

    const QString appDataBase = qEnvironmentVariable("APPDATA");
    if (!appDataBase.isEmpty()) {
        const QString backupDir = QDir(appDataBase).filePath("Melodia/config");
        QDir().mkpath(backupDir);
        QSaveFile backupFile(QDir(backupDir).filePath("settings.json"));
        if (backupFile.open(QFile::WriteOnly) &&
            backupFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
            backupFile.write(jsonBytes) == jsonBytes.size()) {
            backupFile.commit();
        }
    }
}

void MainWindow::loadSettingsFromDisk() {
    QJsonObject root = savedProfile();
    if (root.isEmpty()) root = readSettingsObject("config/settings.default.json");
    QJsonObject app = root["appearance"].toObject();
    if (!app.isEmpty()) {
        m_settings.presetName = app["preset_name"].toString(m_settings.presetName);
        m_settings.themePath = app["theme"].toString(m_settings.themePath);
        const auto readColor = [&app](const QString& name, const QColor& fallback) {
            const QColor parsed(app.value(name).toString());
            return parsed.isValid() ? parsed : fallback;
        };
        m_settings.bgColor = readColor("bg_color", m_settings.bgColor);
        m_settings.textColor = readColor("text_color", m_settings.textColor);
        m_settings.accentColor = readColor("accent_color", m_settings.accentColor);
        m_settings.panelOpacity = app["panel_opacity"].toInt(72);
        m_settings.panelRadius = app["panel_radius"].toInt(14);
        m_settings.fontFamily = app["font_family"].toString("Segoe UI");
        m_settings.wallpaperPath = app["wallpaper_path"].toString("");
        m_settings.windowOpacity = app["window_opacity"].toInt(96);
        m_settings.transparentWindowBg = app["transparent_window_bg"].toBool(false);
        m_settings.showPlaylistCovers = app["show_playlist_covers"].toBool(true);
        m_settings.startupTab = app["startup_tab"].toString(m_settings.startupTab);
        m_settings.lastActiveTab = app["last_active_tab"].toString("Spotify");
        m_settings.windowWidth = app["window_width"].toInt(1372);
        m_settings.windowHeight = app["window_height"].toInt(757);
        m_settings.vignetteIntensity = app["vignette_intensity"].toInt(35);
        m_settings.glowIntensity = app["glow_intensity"].toInt(65);
        m_settings.borderOpacity = app["border_opacity"].toInt(28);
        m_settings.dropdownOpacity = qBound(55, app["dropdown_opacity"].toInt(92), 100);
        m_settings.fontSizeMode = qBound(0, app["font_size_mode"].toInt(1), 2);
    }

    QJsonObject audioObj = root["audio_engine"].toObject();
    if (!audioObj.isEmpty()) {
        int loadedVol = audioObj["volume"].toInt(650);
        if (loadedVol <= 130) loadedVol = qBound(0, loadedVol * 8, 1000);
        m_settings.volume = qBound(0, loadedVol, 1000);
        m_settings.repeatMode = qBound(0, audioObj["repeat_mode"].toInt(0), 2);
        m_settings.shuffleEnabled = audioObj["shuffle_enabled"].toBool(false);
        m_settings.eqPresetName = audioObj["eq_preset"].toString("Flat");
        m_settings.eqPreampDb = audioObj["eq_preamp_db"].toInt(0);

        QJsonArray bandsArr = audioObj["eq_bands_db"].toArray();
        if (bandsArr.size() == 10) {
            m_settings.eqBandsDb.clear();
            for (int i = 0; i < 10; ++i) {
                m_settings.eqBandsDb.append(bandsArr[i].toInt(0));
            }
        }

        QJsonObject customPresetsObj = audioObj["custom_eq_presets"].toObject();
        for (auto it = customPresetsObj.begin(); it != customPresetsObj.end(); ++it) {
            QJsonArray arr = it.value().toArray();
            if (arr.size() == 10) {
                QVector<int> vec;
                for (int i = 0; i < 10; ++i) vec.append(arr[i].toInt(0));
                m_settings.customEqPresets[it.key()] = vec;
            }
        }
    }

    QJsonObject srv = root["services"].toObject();
    if (!srv.isEmpty()) {
        m_settings.yandexToken = srv["yandex_token"].toString();
        m_settings.spotifyClientId = srv["spotify_client_id"].toString();
        m_settings.spotifyClientSecret = srv["spotify_client_secret"].toString();
        m_settings.spotifyRedirectUri = srv["spotify_redirect_uri"].toString("http://127.0.0.1:8888/callback");
    }

    QJsonObject integ = root["integrations"].toObject();
    if (!integ.isEmpty()) {
        m_settings.userNickname = integ["user_nickname"].toString(m_settings.userNickname);
        m_settings.userStatusText = integ["user_status_text"].toString(m_settings.userStatusText);
        m_settings.userAvatarPath = integ["user_avatar_path"].toString("");
        m_settings.discordRpcEnabled = integ["discord_rpc_enabled"].toBool(true);
        m_settings.discordClientId = integ["discord_client_id"].toString(m_settings.discordClientId);
        m_settings.autoStartSystem = SettingsDialog::isSystemAutoStartEnabled();
        m_settings.closeToTray = integ["close_to_tray"].toBool(true);
        m_settings.trayNotifications = integ["tray_notifications"].toBool(true);
        m_settings.downloadFolder = integ["download_folder"].toString("");
        m_settings.githubToken = integ["github_token"].toString("");
        m_settings.githubGistId = integ["github_gist_id"].toString("");
        m_settings.disabledPlugins.clear();
        QJsonArray disArr = integ["disabled_plugins"].toArray();
        for (const auto& val : disArr) {
            QString s = val.toString().trimmed();
            if (!s.isEmpty()) m_settings.disabledPlugins.append(s);
        }
    }
}

void MainWindow::logWindowGeometryDiagnostics(const QString& stage, int reqW, int reqH) {
    QScreen* scr = screen() ? screen() : QGuiApplication::primaryScreen();
    const QRect fullGeom = scr ? scr->geometry() : QRect();
    const QRect availGeom = scr ? scr->availableGeometry() : QRect();
    const double dpr = scr ? scr->devicePixelRatio() : 1.0;
    const double dpi = scr ? scr->logicalDotsPerInch() : 96.0;
    appendDebugLog(QString(
        "[WindowGeom:%1] preset=%2x%3 | actual=%4x%5 | minHint=%6x%7 | screen=%8x%9 (avail=%10x%11) | DPR=%12 (DPI=%13)"
    ).arg(stage)
     .arg(reqW).arg(reqH)
     .arg(width()).arg(height())
     .arg(minimumSizeHint().width()).arg(minimumSizeHint().height())
     .arg(fullGeom.width()).arg(fullGeom.height())
     .arg(availGeom.width()).arg(availGeom.height())
     .arg(dpr, 0, 'f', 2)
     .arg(dpi, 0, 'f', 1));
}

void MainWindow::applyTargetWindowSize(int reqWidth, int reqHeight, bool saveAfterApply) {
    m_applyingWindowSize = true;
    if (isMaximized() || isFullScreen()) {
        showNormal();
    }

    QScreen* scr = screen() ? screen() : QGuiApplication::primaryScreen();
    QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);

    int maxAllowedW = qMax(960, avail.width());
    int maxAllowedH = qMax(620, avail.height() - 16);

    int targetW = qBound(960, reqWidth > 0 ? reqWidth : 1280, maxAllowedW);
    int targetH = qBound(620, reqHeight > 0 ? reqHeight : 720, maxAllowedH);

    if (reqHeight > avail.height()) {
        targetH = qMin(720, maxAllowedH);
    }

    resize(targetW, targetH);

    QRect fg = frameGeometry();
    if (!avail.contains(fg.center()) || fg.bottom() > avail.bottom() || fg.top() < avail.top()) {
        int cx = avail.x() + qMax(0, (avail.width() - width()) / 2);
        int cy = avail.y() + qMax(0, (avail.height() - height()) / 2);
        move(cx, cy);
    }

    m_settings.windowWidth = width();
    m_settings.windowHeight = height();
    if (m_settingsView) {
        m_settingsView->syncResolutionComboFromSettings();
    }
    m_applyingWindowSize = false;

    logWindowGeometryDiagnostics(saveAfterApply ? "PresetApplied" : "RestoreGeometry", reqWidth, reqHeight);
    if (saveAfterApply) {
        saveSettingsToDisk();
    }
}

void MainWindow::syncSourceSwitcherButtons(const QString& activeService) {
    if (m_srcSwitchSpotifyBtn) {
        QSignalBlocker b1(m_srcSwitchSpotifyBtn);
        m_srcSwitchSpotifyBtn->setChecked(activeService == "Spotify");
    }
    if (m_srcSwitchYandexBtn) {
        QSignalBlocker b2(m_srcSwitchYandexBtn);
        m_srcSwitchYandexBtn->setChecked(activeService == "Yandex");
    }
}

void MainWindow::onSwitchPlaybackSource(const QString& targetService) {
    const QString targetSrv = (targetService == "Yandex") ? "Yandex" : "Spotify";
    m_preferredPlaybackSource = targetSrv;
    syncSourceSwitcherButtons(targetSrv);

    if (m_playQueueIndex >= 0 && m_playQueueIndex < m_playQueue.size() &&
        m_playQueue[m_playQueueIndex].sources.contains(targetSrv)) {
        playTrackFromQueue(m_playQueueIndex);
        return;
    }

    // Немедленно останавливаем/ставим на паузу противоположный движок во избежание двойного звука
    if (targetSrv == "Yandex") {
        if (m_isPluginPlayback && m_playbackManager) {
            m_playbackManager->pause();
            m_playbackManager->clearActivePlugin();
        }
        m_isPluginPlayback = false;
    } else {
        audio_stop();
        }

    if (!m_hasCurrentTrack || m_playQueueIndex < 0 || m_playQueueIndex >= m_playQueue.size()) {
        showStatusToast(tr("Источник воспроизведения: %1")
                            .arg(targetSrv == "Spotify" ? "Spotify" : MainWindow::tr("Яндекс Музыка")));
        return;
    }

    TrackItemData baseTrack = m_playQueue[m_playQueueIndex];
    if (baseTrack.service == "Local") {
        showStatusToast(tr("Локальный файл воспроизводится напрямую через Rust DSP"));
        syncSourceSwitcherButtons("Local");
        return;
    }

    uint64_t reqId = ++m_playRequestId;
    int targetIdx = m_playQueueIndex;
    m_isLoadingTrack.store(true);
    setPlaybackStatusText(targetSrv == "Spotify" ? "Поиск трека в Open Spotify..." : "Поиск трека в Яндекс Музыке...");

    std::thread([this, baseTrack, targetSrv, reqId, targetIdx]() {
        bool ok = false;
        QString msg;
        TrackItemData resolvedTrack = baseTrack;

        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager && py::hasattr(m_pyServiceManager, "resolve_track_for_service")) {
                py::dict inDict = trackDataToPyDict(baseTrack);
                py::dict res = m_pyServiceManager.attr("resolve_track_for_service")(inDict, targetSrv.toStdString());
                ok = res.contains("ok") ? res["ok"].cast<bool>() : false;
                if (res.contains("message")) {
                    msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
                }
                if (ok && res.contains("track") && py::isinstance<py::dict>(res["track"])) {
                    py::list tmpList;
                    tmpList.append(res["track"]);
                    QList<TrackItemData> parsed = parsePyTrackList(tmpList);
                    if (!parsed.isEmpty()) {
                        resolvedTrack = parsed.first();
                    }
                }
            }
        } catch (...) {
            ok = false;
            msg = "Ошибка сопоставления трека между источниками";
        }

        QMetaObject::invokeMethod(this, [this, ok, msg, resolvedTrack, targetSrv, reqId, targetIdx]() {
            if (reqId != m_playRequestId.load()) return;
            m_isLoadingTrack.store(false);

            if (!ok) {
                setPlaybackStatusText(targetSrv == "Spotify" ? "Не найдено в Spotify" : "Не найдено в Яндексе");
                syncPlayPauseButtons(false);
                showStatusToast(msg.isEmpty() ? tr("Трек не найден в выбранном сервисе") : msg);
                return;
            }

            if (targetIdx >= 0 && targetIdx < m_playQueue.size()) {
                m_playQueue[targetIdx] = resolvedTrack;
            }
            if (!msg.isEmpty()) {
                appendDebugLog("[SourceSwitch] " + msg);
            }
            playTrackFromQueue(targetIdx);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onOpenLibraryTransferDialog() {
    auto* dlg = new ModalPanel(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle(tr("Перенос медиатеки"));
    dlg->resize(760, 580);
    dlg->setStyleSheet(this->styleSheet());

    auto* root = new QVBoxLayout(dlg);
    root->setContentsMargins(18, 16, 18, 16);
    root->setSpacing(10);

    auto* headerLbl = new QLabel(tr("⇄ Перенос любимых треков и плейлистов (Spotify ↔ Яндекс Музыка)"), dlg);
    headerLbl->setObjectName("sectionHeader");

    auto* formGrid = new QGridLayout();
    formGrid->setSpacing(8);

    auto* dirCombo = new MelodiaComboBox(dlg);
    dirCombo->addItem(tr("Spotify → Яндекс Музыка"), "Yandex");
    dirCombo->addItem(tr("Яндекс Музыка → Spotify"), "Spotify");

    auto* srcModeCombo = new MelodiaComboBox(dlg);
    srcModeCombo->addItem(tr("Избранные треки исходного сервиса"), "auto_liked");
    srcModeCombo->addItem(tr("Публичный плейлист / альбом Spotify (ссылка или URI)"), "spotify_url");
    srcModeCombo->addItem(tr("Файл (.txt / .csv / .json) или список ссылок"), "file_or_links");

    auto* inputEdit = new QLineEdit(dlg);
    inputEdit->setPlaceholderText(tr("Вставьте ссылку Spotify, список треков или выберите файл..."));

    auto* browseBtn = new QPushButton(tr("📂 Файл..."), dlg);
    browseBtn->setCursor(Qt::PointingHandCursor);
    connect(browseBtn, &QPushButton::clicked, dlg, [dlg, inputEdit, srcModeCombo]() {
        QString filePath = QFileDialog::getOpenFileName(
            dlg,
            tr("Выберите файл со списком треков или ссылок"),
            QString(),
            tr("Списки треков (*.txt *.csv *.json);;Все файлы (*.*)")
        );
        if (!filePath.isEmpty()) {
            srcModeCombo->setCurrentIndex(2);
            inputEdit->setText(filePath);
        }
    });

    auto* playlistNameEdit = new QLineEdit(dlg);
    playlistNameEdit->setPlaceholderText(tr("Опционально: создать плейлист в целевом сервисе с этим названием"));

    formGrid->addWidget(new QLabel(tr("Направление:"), dlg), 0, 0);
    formGrid->addWidget(dirCombo, 0, 1, 1, 2);
    formGrid->addWidget(new QLabel(tr("Источник:"), dlg), 1, 0);
    formGrid->addWidget(srcModeCombo, 1, 1, 1, 2);
    formGrid->addWidget(new QLabel(tr("Ссылка / файл:"), dlg), 2, 0);
    formGrid->addWidget(inputEdit, 2, 1);
    formGrid->addWidget(browseBtn, 2, 2);
    formGrid->addWidget(new QLabel(tr("Плейлист:"), dlg), 3, 0);
    formGrid->addWidget(playlistNameEdit, 3, 1, 1, 2);

    auto* summaryLbl = new QLabel(tr("Выберите параметры и нажмите «Найти и сопоставить»."), dlg);
    summaryLbl->setWordWrap(true);

    auto* tabs = new QTabWidget(dlg);
    auto* matchedList = new QListWidget(dlg);
    auto* unmatchedList = new QListWidget(dlg);
    tabs->addTab(matchedList, tr("Совпадения (%1)").arg(0));
    tabs->addTab(unmatchedList, tr("Без совпадений (%1)").arg(0));

    auto* btnScan = new QPushButton(tr("🔍 Найти и сопоставить"), dlg);
    btnScan->setObjectName("accentPrimaryBtn");
    btnScan->setCursor(Qt::PointingHandCursor);

    auto* btnRetry = new QPushButton(tr("🔄 Повторить поиск для несовпавших"), dlg);
    btnRetry->setCursor(Qt::PointingHandCursor);
    btnRetry->setEnabled(false);

    auto* btnExecute = new QPushButton(tr("✅ Массово добавить выбранные"), dlg);
    btnExecute->setObjectName("accentPrimaryBtn");
    btnExecute->setCursor(Qt::PointingHandCursor);
    btnExecute->setEnabled(false);

    auto* btnClose = new QPushButton(MainWindow::tr("Закрыть"), dlg);
    btnClose->setCursor(Qt::PointingHandCursor);
    connect(btnClose, &QPushButton::clicked, dlg, &QDialog::accept);

    auto matchedJsonStore = std::make_shared<QList<QByteArray>>();
    auto unmatchedJsonRaw = std::make_shared<QByteArray>("[]");

    auto populateTransferLists = [matchedList, unmatchedList, tabs, btnRetry, btnExecute, matchedJsonStore, unmatchedJsonRaw](
                                     const QByteArray& matchedArrBytes,
                                     const QByteArray& unmatchedArrBytes) {
        matchedList->clear();
        unmatchedList->clear();
        matchedJsonStore->clear();
        *unmatchedJsonRaw = unmatchedArrBytes;

        QJsonDocument mDoc = QJsonDocument::fromJson(matchedArrBytes);
        QJsonArray mArr = mDoc.array();
        int checkedCount = 0;

        for (const QJsonValue& val : mArr) {
            QJsonObject obj = val.toObject();
            QJsonObject src = obj.value("source_track").toObject();
            QJsonObject tgt = obj.value("target_track").toObject();
            bool exists = obj.value("already_exists").toBool(false);

            QByteArray compactTarget = QJsonDocument(tgt).toJson(QJsonDocument::Compact);
            matchedJsonStore->append(compactTarget);

            QString label = QString("%1 — %2  →  %3 — %4%5")
                                .arg(src.value("artist").toString(),
                                     src.value("title").toString(),
                                     tgt.value("artist").toString(),
                                     tgt.value("title").toString(),
                                     exists ? tr("  [Уже в медиатеке]") : QString{});
            auto* item = new QListWidgetItem(label, matchedList);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(exists ? Qt::Unchecked : Qt::Checked);
            if (!exists) ++checkedCount;
        }

        QJsonDocument uDoc = QJsonDocument::fromJson(unmatchedArrBytes);
        QJsonArray uArr = uDoc.array();
        for (const QJsonValue& val : uArr) {
            QJsonObject src = val.toObject();
            QString label = QString("%1 — %2")
                                .arg(src.value("artist").toString(), src.value("title").toString());
            new QListWidgetItem(label, unmatchedList);
        }

        tabs->setTabText(0, tr("Совпадения (%1)").arg(mArr.size()));
        tabs->setTabText(1, tr("Без совпадений (%1)").arg(uArr.size()));
        btnRetry->setEnabled(!uArr.isEmpty());
        btnExecute->setEnabled(!mArr.isEmpty());
        btnExecute->setText(tr("✅ Массово добавить выбранные (%1)").arg(checkedCount));
    };

    connect(matchedList, &QListWidget::itemChanged, dlg, [matchedList, btnExecute](QListWidgetItem*) {
        int cnt = 0;
        for (int i = 0; i < matchedList->count(); ++i) {
            if (matchedList->item(i)->checkState() == Qt::Checked) ++cnt;
        }
        btnExecute->setText(tr("✅ Массово добавить выбранные (%1)").arg(cnt));
    });

    connect(btnScan, &QPushButton::clicked, dlg, [this, dlg, dirCombo, srcModeCombo, inputEdit, summaryLbl, btnScan, populateTransferLists]() {
        QString targetSrv = dirCombo->currentData().toString();
        QString mode = srcModeCombo->currentData().toString();
        if (mode == "auto_liked") {
            mode = (targetSrv == "Yandex") ? "spotify_liked" : "yandex_liked";
        }
        QString extra = inputEdit->text().trimmed();

        btnScan->setEnabled(false);
        summaryLbl->setText(tr("Выполняется импорт и сопоставление композиций..."));

        std::thread([this, dlg, targetSrv, mode, extra, summaryLbl, btnScan, populateTransferLists]() {
            QString msg = tr("Ошибка сопоставления");
            QByteArray matchedBytes = "[]";
            QByteArray unmatchedBytes = "[]";
            try {
                py::gil_scoped_acquire acquire;
                if (m_pyServiceManager && py::hasattr(m_pyServiceManager, "transfer_preview")) {
                    py::dict res = m_pyServiceManager.attr("transfer_preview")(
                        mode.toStdString(), targetSrv.toStdString(), extra.toStdString()
                    );
                    if (res.contains("message")) {
                        msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
                    }
                    py::module_ jsonMod = py::module_::import("json");
                    if (res.contains("matched")) {
                        matchedBytes = QByteArray::fromStdString(jsonMod.attr("dumps")(res["matched"]).cast<std::string>());
                    }
                    if (res.contains("unmatched")) {
                        unmatchedBytes = QByteArray::fromStdString(jsonMod.attr("dumps")(res["unmatched"]).cast<std::string>());
                    }
                }
            } catch (...) {}

            QMetaObject::invokeMethod(dlg, [msg, matchedBytes, unmatchedBytes, summaryLbl, btnScan, populateTransferLists]() {
                btnScan->setEnabled(true);
                summaryLbl->setText(msg);
                populateTransferLists(matchedBytes, unmatchedBytes);
            }, Qt::QueuedConnection);
        }).detach();
    });

    connect(btnRetry, &QPushButton::clicked, dlg, [this, dlg, dirCombo, summaryLbl, btnRetry, matchedList, unmatchedList, tabs, matchedJsonStore, unmatchedJsonRaw]() {
        QString targetSrv = dirCombo->currentData().toString();
        QByteArray rawUnmatched = *unmatchedJsonRaw;
        btnRetry->setEnabled(false);
        summaryLbl->setText(tr("Повторный поиск с упрощёнными метаданными..."));

        std::thread([this, dlg, targetSrv, rawUnmatched, summaryLbl, btnRetry, matchedList, unmatchedList, tabs, matchedJsonStore, unmatchedJsonRaw]() {
            QString msg;
            QByteArray newMatchedBytes = "[]";
            QByteArray remUnmatchedBytes = "[]";
            try {
                py::gil_scoped_acquire acquire;
                if (m_pyServiceManager && py::hasattr(m_pyServiceManager, "transfer_retry_unmatched")) {
                    py::dict res = m_pyServiceManager.attr("transfer_retry_unmatched")(
                        rawUnmatched.toStdString(), targetSrv.toStdString()
                    );
                    if (res.contains("message")) {
                        msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
                    }
                    py::module_ jsonMod = py::module_::import("json");
                    if (res.contains("matched")) {
                        newMatchedBytes = QByteArray::fromStdString(jsonMod.attr("dumps")(res["matched"]).cast<std::string>());
                    }
                    if (res.contains("unmatched")) {
                        remUnmatchedBytes = QByteArray::fromStdString(jsonMod.attr("dumps")(res["unmatched"]).cast<std::string>());
                    }
                }
            } catch (...) {}

            QMetaObject::invokeMethod(dlg, [msg, newMatchedBytes, remUnmatchedBytes, summaryLbl, btnRetry, matchedList, unmatchedList, tabs, matchedJsonStore, unmatchedJsonRaw]() {
                QJsonArray newlyMatched = QJsonDocument::fromJson(newMatchedBytes).array();
                for (const QJsonValue& val : newlyMatched) {
                    QJsonObject obj = val.toObject();
                    QJsonObject src = obj.value("source_track").toObject();
                    QJsonObject tgt = obj.value("target_track").toObject();
                    matchedJsonStore->append(QJsonDocument(tgt).toJson(QJsonDocument::Compact));
                    QString label = QString("%1 — %2  →  %3 — %4  [Найдено при повторе]")
                                        .arg(src.value("artist").toString(), src.value("title").toString(),
                                             tgt.value("artist").toString(), tgt.value("title").toString());
                    auto* item = new QListWidgetItem(label, matchedList);
                    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                    item->setCheckState(Qt::Checked);
                }

                unmatchedList->clear();
                *unmatchedJsonRaw = remUnmatchedBytes;
                QJsonArray remArr = QJsonDocument::fromJson(remUnmatchedBytes).array();
                for (const QJsonValue& val : remArr) {
                    QJsonObject src = val.toObject();
                    new QListWidgetItem(QString("%1 — %2").arg(src.value("artist").toString(), src.value("title").toString()), unmatchedList);
                }

                tabs->setTabText(0, tr("Совпадения (%1)").arg(matchedList->count()));
                tabs->setTabText(1, tr("Без совпадений (%1)").arg(remArr.size()));
                btnRetry->setEnabled(!remArr.isEmpty());
                summaryLbl->setText(msg);
            }, Qt::QueuedConnection);
        }).detach();
    });

    connect(btnExecute, &QPushButton::clicked, dlg, [this, dlg, dirCombo, playlistNameEdit, matchedList, matchedJsonStore, summaryLbl, btnExecute]() {
        QJsonArray selectedTracks;
        for (int i = 0; i < matchedList->count() && i < matchedJsonStore->size(); ++i) {
            if (matchedList->item(i)->checkState() == Qt::Checked) {
                QJsonDocument d = QJsonDocument::fromJson(matchedJsonStore->at(i));
                if (d.isObject()) selectedTracks.append(d.object());
            }
        }
        if (selectedTracks.isEmpty()) {
            summaryLbl->setText(tr("Отметьте галочками хотя бы одну композицию для переноса."));
            return;
        }

        QString targetSrv = dirCombo->currentData().toString();
        QString plName = playlistNameEdit->text().trimmed();
        QByteArray payloadJson = QJsonDocument(selectedTracks).toJson(QJsonDocument::Compact);

        btnExecute->setEnabled(false);
        summaryLbl->setText(tr("Выполняется массовое добавление треков..."));

        std::thread([this, dlg, targetSrv, payloadJson, plName, summaryLbl, btnExecute]() {
            QString msg = "Перенос завершён";
            try {
                py::gil_scoped_acquire acquire;
                if (m_pyServiceManager && py::hasattr(m_pyServiceManager, "transfer_execute")) {
                    py::dict res = m_pyServiceManager.attr("transfer_execute")(
                        targetSrv.toStdString(), payloadJson.toStdString(), plName.toStdString()
                    );
                    if (res.contains("message")) {
                        msg = QString::fromStdString(py::str(res["message"]).cast<std::string>());
                    }
                }
            } catch (...) {}

            QMetaObject::invokeMethod(this, [this, dlg, msg, summaryLbl, btnExecute]() {
                if (dlg) {
                    btnExecute->setEnabled(true);
                    summaryLbl->setText(msg);
                }
                m_tabTrackCache.clear();
                refreshSidebarPlaylistsAsync();
                showStatusToast(msg);
            }, Qt::QueuedConnection);
        }).detach();
    });

    auto* bottomRow = new QHBoxLayout();
    bottomRow->addWidget(btnScan);
    bottomRow->addWidget(btnRetry);
    bottomRow->addStretch();
    bottomRow->addWidget(btnExecute);
    bottomRow->addWidget(btnClose);

    root->addWidget(headerLbl);
    root->addLayout(formGrid);
    root->addWidget(summaryLbl);
    root->addWidget(tabs, 1);
    root->addLayout(bottomRow);

    dlg->exec();
}


void MainWindow::updateNowPlayingCover(const TrackItemData& tr) {
    if (!m_nowPlayingCover) return;

    const auto id = !tr.trackId.isEmpty() ? tr.trackId : (!tr.spotifyUri.isEmpty() ? tr.spotifyUri : tr.url);
    const QStringList identity{tr.service, id};
    if (m_deckCoverIdentity != identity) {
        m_deckCoverIdentity = identity;
        m_nowPlayingCover->setPixmap({});
        m_nowPlayingCover->setText("♪");
    }
    const auto coverReqId = ++m_coverRequestId;

    auto applyRoundedPixmap = [this](const QPixmap& src) {
        if (src.isNull() || !m_nowPlayingCover) return;
        QPixmap rounded(46, 46);
        rounded.fill(Qt::transparent);
        QPainter p(&rounded);
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath clip;
        clip.addRoundedRect(0, 0, 46, 46, 7, 7);
        p.setClipPath(clip);
        p.drawPixmap(0, 0, src.scaled(46, 46, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        const bool showingArtwork = !m_nowPlayingCover->pixmap().isNull();
        m_nowPlayingCover->setText(QString());
        m_nowPlayingCover->setPixmap(rounded);
        if (!showingArtwork) UiMotion::fadeIn(m_nowPlayingCover);
    };

    if (!tr.coverPath.isEmpty() && QFile::exists(tr.coverPath)) {
        QPixmap src(tr.coverPath);
        if (!src.isNull()) {
            applyRoundedPixmap(src);
            return;
        }
    }

    const auto imageUrl = CoverImage::remoteUrl(tr.coverUrl);
    if (imageUrl.isEmpty()) return;

    const auto url = imageUrl.toString();
    const auto hash = QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Md5).toHex().left(14);
    const auto cachePath = QString("assets/covers/cache/qt_%1.jpg").arg(QString::fromLatin1(hash));
    if (QFileInfo::exists(cachePath)) {
        const QPixmap cached(cachePath);
        if (!cached.isNull()) {
            applyRoundedPixmap(cached);
            return;
        }
    }

    loadCatalogImage(url, std::nullopt, [this, coverReqId, applyRoundedPixmap](const QPixmap& downloaded) {
        if (coverReqId != m_coverRequestId.load() || !m_hasCurrentTrack) return;
        applyRoundedPixmap(downloaded);
    });
}

void MainWindow::applyConfirmedTrackToDeck(const TrackItemData& tr) {
    const auto serviceBadge = QString("%1  •  %2").arg(tr.artist, tr.service);
    if (m_nowPlayingTitle && m_nowPlayingTitle->text() != tr.title) {
        m_nowPlayingTitle->setText(tr.title);
        UiMotion::fadeIn(m_nowPlayingTitle, 155, 0.55);
    }
    if (m_nowPlayingServiceBadge && m_nowPlayingServiceBadge->text() != serviceBadge) {
        m_nowPlayingServiceBadge->setText(serviceBadge);
        UiMotion::fadeIn(m_nowPlayingServiceBadge, 155, 0.55);
    }
    if (m_seekSlider) m_seekSlider->setValue(0);
    if (m_elapsedTimeLabel) m_elapsedTimeLabel->setText("00:00");
    if (m_totalTimeLabel) m_totalTimeLabel->setText(formatTimeMmSs(tr.durationMs));

    updateNowPlayingCover(tr);

    if (m_deckHeartBtn) {
        if (tr.likedYm && tr.likedSp) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_both.svg"));
        else if (tr.likedYm) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_ym.svg"));
        else if (tr.likedSp) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_sp.svg"));
        else m_deckHeartBtn->setIcon(paletteIcon("assets/icons/heart_outline.svg", m_effectiveTextColor));
    }
}
