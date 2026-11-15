#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "MainWindow.h"
#include "RustAudioBridge.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QFileDialog>
#include <QInputDialog>
#include <QFile>
#include <QDir>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QLinearGradient>
#include <QFontDatabase>
#include <QMenu>
#include <QAction>
#include <QWindow>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QCloseEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QApplication>
#include <QStyle>
#include <QMetaObject>
#include <QPair>
#include <QDateTime>
#include <QRandomGenerator>
#include <QShowEvent>
#include <QPropertyAnimation>
#include <QParallelAnimationGroup>
#include <QEasingCurve>
#include <cmath>
#include <thread>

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
    if (contrast >= 3.5) {
        return preferredTx;
    }
    return (bgLum > 0.48) ? QColor("#23203a") : QColor("#f3eaff");
}

QColor MainWindow::contrastColorForFill(const QColor& fill) {
    return (relativeLuminance(fill) > 0.45) ? QColor("#1a1326") : QColor("#ffffff");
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

// ==================== VisualizerWidget ====================

VisualizerWidget::VisualizerWidget(QWidget* parent) : QWidget(parent) {
    setFixedHeight(14);
    setMinimumWidth(190);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

void VisualizerWidget::setAccentColor(const QColor& c) {
    m_accent = c;
    update();
}

void VisualizerWidget::updateSpectrum() {
    audio_get_spectrum(m_bins, 32);
    update();
}

void VisualizerWidget::clearSpectrum() {
    for (int i = 0; i < 32; ++i) m_bins[i] = 0.0f;
    update();
}

void VisualizerWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    int w = width();
    int h = height();
    int barCount = 26;
    int spacing = 3;
    int totalSpacing = (barCount - 1) * spacing;
    int barWidth = qMax(3, (w - totalSpacing) / barCount);
    int actualTotalW = barCount * barWidth + totalSpacing;
    int startX = qMax(0, (w - actualTotalW) / 2);

    QLinearGradient grad(0, h, 0, 0);
    QColor bottomCol = m_accent;
    bottomCol.setAlpha(175);
    QColor topCol = m_accent.lighter(128);
    topCol.setAlpha(230);
    grad.setColorAt(0.0, bottomCol);
    grad.setColorAt(1.0, topCol);

    p.setBrush(grad);
    p.setPen(Qt::NoPen);

    for (int i = 0; i < barCount; ++i) {
        float val = qBound(0.06f, m_bins[i], 1.0f);
        int barH = qMax(2, static_cast<int>(val * (h - 2)));
        int x = startX + i * (barWidth + spacing);
        int y = h - barH;
        p.drawRoundedRect(x, y, barWidth, barH, 1.5, 1.5);
    }
}

// ==================== MainWindow ====================

MainWindow::MainWindow(bool startMinimized, QWidget* parent) : QMainWindow(parent), m_startMinimized(startMinimized) {
    setupFramelessWindow();
    loadSettingsFromDisk();
    resize(m_settings.windowWidth, m_settings.windowHeight);
    loadBundledFonts();

    audio_init();
    onEq10BandUpdated();

    try {
        py::gil_scoped_acquire acquire;
        py::module_ sys = py::module_::import("sys");
        sys.attr("path").attr("append")("python_services");
        m_pyMusicModule = py::module_::import("music_services");
        m_pyServiceManager = m_pyMusicModule.attr("ServiceManager")();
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

    setupUi();
    setupSystemTray();
    applyWin11DwmAttributes();
    applyVisualCustomization();
    applyLogarithmicVolume(m_settings.volume);

    appendDebugLog("[System] Melodia (Мелодия) v3.1 запущена (WASAPI x64 + LocalStreamProxy)");
    pollPythonDebugLogs();
    onSelectServiceTab("Yandex");

    m_spectrumTimer = new QTimer(this);
    connect(m_spectrumTimer, &QTimer::timeout, this, &MainWindow::onEngineStateTick);
    m_spectrumTimer->start(160);
}

MainWindow::~MainWindow() {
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
    setWindowTitle("Melodia (Мелодия) v3.1");
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowMinMaxButtonsHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowIcon(QIcon("assets/app_icon.ico"));
    resize(1372, 757);
}

void MainWindow::applyWin11DwmAttributes() {
#ifdef _WIN32
    HWND hwnd = reinterpret_cast<HWND>(winId());
    BOOL dark = (relativeLuminance(m_settings.bgColor) < 0.5) ? TRUE : FALSE;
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
    auto* topBarLayout = new QHBoxLayout(m_topGlassBar);
    topBarLayout->setContentsMargins(14, 8, 14, 10);
    topBarLayout->setSpacing(8);

    auto* brandLabel = new QLabel("◈ Melodia", m_topGlassBar);
    brandLabel->setObjectName("brandHeaderLabel");

    m_tabYandexBtn = new QPushButton("Яндекс", m_topGlassBar);
    m_tabSpotifyBtn = new QPushButton("Spotify", m_topGlassBar);
    m_tabLocalBtn = new QPushButton("Локальные", m_topGlassBar);

    for (auto* b : {m_tabYandexBtn, m_tabSpotifyBtn, m_tabLocalBtn}) {
        b->setCheckable(true);
        b->setObjectName("serviceTabBtn");
        b->setCursor(Qt::PointingHandCursor);
    }
    m_tabYandexBtn->setChecked(true);

    m_topTabIndicator = new QWidget(m_topGlassBar);
    m_topTabIndicator->setObjectName("topTabAccentIndicator");
    m_topTabIndicator->setFixedHeight(3);
    m_topTabIndicator->setAttribute(Qt::WA_TransparentForMouseEvents, true);

    connect(m_tabYandexBtn, &QPushButton::clicked, this, [this]() { onSelectServiceTab("Yandex"); });
    connect(m_tabSpotifyBtn, &QPushButton::clicked, this, [this]() { onSelectServiceTab("Spotify"); });
    connect(m_tabLocalBtn, &QPushButton::clicked, this, [this]() { onSelectServiceTab("Local"); });

    m_mergeLibraryBtn = new QPushButton("Объединить", m_topGlassBar);
    m_mergeLibraryBtn->setIcon(QIcon("assets/icons/merge.svg"));
    m_mergeLibraryBtn->setCheckable(true);
    m_mergeLibraryBtn->setObjectName("mergeLibraryToggleBtn");
    m_mergeLibraryBtn->setCursor(Qt::PointingHandCursor);
    m_mergeLibraryBtn->setToolTip("Объединить медиатеку Яндекс Музыки, Spotify и локальных папок");
    connect(m_mergeLibraryBtn, &QPushButton::toggled, this, &MainWindow::onToggleMergeLibrary);

    m_smartShuffleBtn = new QPushButton(QIcon("assets/icons/shuffle.svg"), "", m_topGlassBar);
    m_smartShuffleBtn->setObjectName("iconOnlyBtn");
    m_smartShuffleBtn->setFixedSize(32, 32);
    m_smartShuffleBtn->setToolTip("Умное перемешивание (Smart Shuffle)");
    m_smartShuffleBtn->setCursor(Qt::PointingHandCursor);
    connect(m_smartShuffleBtn, &QPushButton::clicked, this, &MainWindow::onSmartShuffleClicked);

    m_searchEdit = new QLineEdit(m_topGlassBar);
    m_searchEdit->setObjectName("minimalSearchInput");
    m_searchEdit->setMinimumWidth(220);
    m_searchEdit->addAction(QIcon("assets/icons/search.svg"), QLineEdit::LeadingPosition);
    m_searchEdit->setPlaceholderText("Поиск треков, альбомов, исполнителей...");
    m_searchEdit->setClearButtonEnabled(true);

    m_searchScopeCombo = new QComboBox(m_topGlassBar);
    m_searchScopeCombo->addItem("Все источники", "All");
    m_searchScopeCombo->addItem("Яндекс", "Yandex");
    m_searchScopeCombo->addItem("Spotify", "Spotify");
    m_searchScopeCombo->addItem("Локальные", "Local");
    m_searchScopeCombo->setMinimumWidth(156);

    m_globalSearchBtn = new QPushButton("Найти", m_topGlassBar);
    m_globalSearchBtn->setObjectName("accentPrimaryBtn");
    m_globalSearchBtn->setCursor(Qt::PointingHandCursor);

    m_searchDebounceTimer = new QTimer(this);
    m_searchDebounceTimer->setSingleShot(true);
    m_searchDebounceTimer->setInterval(550);

    connect(m_searchEdit, &QLineEdit::textEdited, this, &MainWindow::onSearchTextEdited);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &MainWindow::onTriggerGlobalSearch);
    connect(m_globalSearchBtn, &QPushButton::clicked, this, &MainWindow::onTriggerGlobalSearch);
    connect(m_searchDebounceTimer, &QTimer::timeout, this, &MainWindow::onTriggerGlobalSearch);

    m_topAvatarLabel = new QLabel(m_topGlassBar);
    m_topAvatarLabel->setFixedSize(30, 30);
    m_topNicknameBtn = new QPushButton(m_settings.userNickname, m_topGlassBar);
    m_topNicknameBtn->setCursor(Qt::PointingHandCursor);
    m_topNicknameBtn->setToolTip("Открыть профиль слушателя и Discord Rich Presence");
    connect(m_topNicknameBtn, &QPushButton::clicked, this, [this]() { onOpenSettingsModal(3); });

    topBarLayout->addWidget(brandLabel);
    topBarLayout->addSpacing(4);
    topBarLayout->addWidget(m_tabYandexBtn);
    topBarLayout->addWidget(m_tabSpotifyBtn);
    topBarLayout->addWidget(m_tabLocalBtn);
    topBarLayout->addWidget(m_mergeLibraryBtn);
    topBarLayout->addWidget(m_smartShuffleBtn);
    topBarLayout->addSpacing(6);
    topBarLayout->addWidget(m_searchEdit, 1);
    topBarLayout->addWidget(m_searchScopeCombo);
    topBarLayout->addWidget(m_globalSearchBtn);
    topBarLayout->addSpacing(6);
    topBarLayout->addWidget(m_topAvatarLabel);
    topBarLayout->addWidget(m_topNicknameBtn);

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
    leftLayout->setContentsMargins(10, 12, 10, 12);
    leftLayout->setSpacing(8);

    auto* plHeaderRow = new QHBoxLayout();
    plHeaderRow->setSpacing(4);
    auto* plTitle = new QLabel("ПЛЕЙЛИСТЫ", m_leftGlassPane);
    plTitle->setObjectName("sectionSubHeader");
    plTitle->setMinimumWidth(85);

    auto* btnNewPl = new QPushButton(QIcon("assets/icons/plus.svg"), "", m_leftGlassPane);
    btnNewPl->setObjectName("iconOnlyBtn");
    btnNewPl->setIconSize(QSize(15, 15));
    btnNewPl->setFixedSize(26, 26);
    btnNewPl->setToolTip("Создать новый плейлист");
    btnNewPl->setCursor(Qt::PointingHandCursor);
    connect(btnNewPl, &QPushButton::clicked, this, [this]() {
        TrackItemData dummy = m_hasCurrentTrack ? m_currentTrack : TrackItemData{
            "init_track", "Избранный трек", "Melodia", "Synthwave", "",
            (m_activeService == "Spotify") ? "Spotify" : "Yandex",
            "", "", false, false
        };
        onAddToPlaylistMenu(dummy, QCursor::pos());
    });

    auto* addFolderBtn = new QPushButton(QIcon("assets/icons/folder.svg"), "", m_leftGlassPane);
    addFolderBtn->setObjectName("iconOnlyBtn");
    addFolderBtn->setIconSize(QSize(15, 15));
    addFolderBtn->setFixedSize(26, 26);
    addFolderBtn->setToolTip("Добавить локальную папку с аудиофайлами");
    addFolderBtn->setCursor(Qt::PointingHandCursor);
    connect(addFolderBtn, &QPushButton::clicked, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(this, "Выберите папку с аудиофайлами");
        if (!dir.isEmpty()) {
            showStatusToast("Сканирование локальной папки...");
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

    m_trackListHeaderLabel = new QLabel("Моя музыка", m_rightGlassPane);
    m_trackListHeaderLabel->setObjectName("mainSectionTitle");

    m_trackListWidget = new QListWidget(m_rightGlassPane);
    m_trackListWidget->setObjectName("mainTrackListWidget");
    m_trackListWidget->setContextMenuPolicy(Qt::CustomContextMenu);
    m_trackListWidget->setSelectionMode(QAbstractItemView::SingleSelection);

    connect(m_trackListWidget, &QListWidget::itemClicked, this, &MainWindow::onTrackItemClicked);
    connect(m_trackListWidget, &QWidget::customContextMenuRequested, this, &MainWindow::onTrackListContextMenu);

    m_emptyStateWidget = new QWidget(m_rightGlassPane);
    auto* emptyLayout = new QVBoxLayout(m_emptyStateWidget);
    emptyLayout->setAlignment(Qt::AlignCenter);
    emptyLayout->setSpacing(10);

    auto* emptyTitle = new QLabel("Медиатека пока пуста", m_emptyStateWidget);
    emptyTitle->setObjectName("mainSectionTitle");
    emptyTitle->setAlignment(Qt::AlignCenter);

    auto* emptyDesc = new QLabel(
        "Подключите аккаунт Яндекс Музыки или Spotify в настройках,\n"
        "воспользуйтесь поиском сверху или добавьте локальную папку с музыкой.",
        m_emptyStateWidget
    );
    emptyDesc->setObjectName("nowPlayingSubLabel");
    emptyDesc->setAlignment(Qt::AlignCenter);

    auto* emptyConnectBtn = new QPushButton("Подключить Яндекс Музыку / Spotify", m_emptyStateWidget);
    emptyConnectBtn->setObjectName("accentPrimaryBtn");
    emptyConnectBtn->setCursor(Qt::PointingHandCursor);
    connect(emptyConnectBtn, &QPushButton::clicked, this, [this]() { onOpenSettingsModal(2); });

    emptyLayout->addWidget(emptyTitle);
    emptyLayout->addWidget(emptyDesc);
    emptyLayout->addSpacing(4);
    emptyLayout->addWidget(emptyConnectBtn, 0, Qt::AlignCenter);
    m_emptyStateWidget->hide();

    rightLayout->addWidget(m_trackListHeaderLabel);
    rightLayout->addWidget(m_trackListWidget, 1);
    rightLayout->addWidget(m_emptyStateWidget, 1);

    m_mainSplitter->addWidget(m_leftGlassPane);
    m_mainSplitter->addWidget(m_rightGlassPane);
    m_mainSplitter->setStretchFactor(0, 0);
    m_mainSplitter->setStretchFactor(1, 1);
    m_mainSplitter->setSizes({195, 980});

    // Панель быстрого запуска «Моей волны» над нижней панелью
    auto* waveQuickBar = new QWidget(workspaceWidget);
    waveQuickBar->setObjectName("waveQuickPanel");
    waveQuickBar->setFixedHeight(38);
    auto* waveBarLayout = new QHBoxLayout(waveQuickBar);
    waveBarLayout->setContentsMargins(14, 4, 14, 4);
    waveBarLayout->setSpacing(8);

    auto* waveCaption = new QLabel("ПОТОК:", waveQuickBar);
    waveCaption->setObjectName("sectionSubHeader");

    m_waveAllBtn = new QPushButton(QIcon("assets/icons/wave.svg"), " Моя волна (Общая)", waveQuickBar);
    m_waveYmBtn = new QPushButton("Волна Яндекс", waveQuickBar);
    m_waveSpBtn = new QPushButton("Волна Spotify", waveQuickBar);

    for (auto* wb : {m_waveAllBtn, m_waveYmBtn, m_waveSpBtn}) {
        wb->setObjectName("wavePillBtn");
        wb->setCursor(Qt::PointingHandCursor);
    }

    connect(m_waveAllBtn, &QPushButton::clicked, this, [this]() { onTriggerWaveStream("All"); });
    connect(m_waveYmBtn, &QPushButton::clicked, this, [this]() { onTriggerWaveStream("Yandex"); });
    connect(m_waveSpBtn, &QPushButton::clicked, this, [this]() { onTriggerWaveStream("Spotify"); });

    m_playbackStatusLabel = new QLabel("Ожидание", waveQuickBar);
    m_playbackStatusLabel->setObjectName("playbackStatusPill");

    waveBarLayout->addWidget(waveCaption);
    waveBarLayout->addWidget(m_waveAllBtn);
    waveBarLayout->addWidget(m_waveYmBtn);
    waveBarLayout->addWidget(m_waveSpBtn);
    waveBarLayout->addStretch();
    waveBarLayout->addWidget(m_playbackStatusLabel);

    // Нижняя панель плеера (78px) с компактными минималистичными кнопками
    auto* bottomDeck = new QWidget(workspaceWidget);
    bottomDeck->setObjectName("playerBottomDeck");
    bottomDeck->setFixedHeight(78);
    auto* deckLayout = new QHBoxLayout(bottomDeck);
    deckLayout->setContentsMargins(16, 6, 16, 6);
    deckLayout->setSpacing(12);

    m_nowPlayingCover = new QLabel(bottomDeck);
    m_nowPlayingCover->setFixedSize(46, 46);
    m_nowPlayingCover->setAlignment(Qt::AlignCenter);
    m_nowPlayingCover->setText("♪");

    auto* trackInfoLayout = new QVBoxLayout();
    trackInfoLayout->setContentsMargins(0, 2, 0, 2);
    trackInfoLayout->setSpacing(2);
    m_nowPlayingTitle = new QLabel("Ничего не играет", bottomDeck);
    m_nowPlayingTitle->setObjectName("nowPlayingLabel");
    m_nowPlayingServiceBadge = new QLabel("Выбери трек в списке или запусти «Мою волну»", bottomDeck);
    m_nowPlayingServiceBadge->setObjectName("nowPlayingSubLabel");
    trackInfoLayout->addWidget(m_nowPlayingTitle);
    trackInfoLayout->addWidget(m_nowPlayingServiceBadge);

    auto* centerTransportColumn = new QVBoxLayout();
    centerTransportColumn->setContentsMargins(0, 0, 0, 0);
    centerTransportColumn->setSpacing(3);

    auto* transportBtnsRow = new QHBoxLayout();
    transportBtnsRow->setContentsMargins(0, 0, 0, 0);
    transportBtnsRow->setSpacing(8);
    transportBtnsRow->setAlignment(Qt::AlignHCenter);

    m_deckShuffleBtn = new QToolButton(bottomDeck);
    m_deckShuffleBtn->setIcon(QIcon("assets/icons/shuffle.svg"));
    m_deckShuffleBtn->setIconSize(QSize(15, 15));
    m_deckShuffleBtn->setFixedSize(30, 30);
    m_deckShuffleBtn->setCheckable(true);
    m_deckShuffleBtn->setChecked(m_settings.shuffleEnabled);
    m_deckShuffleBtn->setObjectName("trackActionBtn");
    m_deckShuffleBtn->setToolTip("Перемешивание очереди (Shuffle)");
    m_deckShuffleBtn->setCursor(Qt::PointingHandCursor);
    connect(m_deckShuffleBtn, &QToolButton::toggled, this, &MainWindow::onToggleDeckShuffle);

    auto* btnPrev = new QPushButton(QIcon("assets/icons/prev.svg"), "", bottomDeck);
    btnPrev->setObjectName("iconOnlyBtn");
    btnPrev->setFixedSize(32, 32);
    btnPrev->setIconSize(QSize(16, 16));
    btnPrev->setCursor(Qt::PointingHandCursor);
    btnPrev->setToolTip("Предыдущий трек");

    m_btnPlayPause = new QPushButton(bottomDeck);
    m_btnPlayPause->setObjectName("circularPlayPauseBtn");
    m_btnPlayPause->setFixedSize(38, 38);
    m_btnPlayPause->setIconSize(QSize(17, 17));
    m_btnPlayPause->setCursor(Qt::PointingHandCursor);
    m_btnPlayPause->setToolTip("Играть / Пауза");

    m_playBtnGlow = new QGraphicsDropShadowEffect(m_btnPlayPause);
    m_playBtnGlow->setBlurRadius(12);
    m_playBtnGlow->setOffset(0, 0);
    m_playBtnGlow->setColor(QColor(255, 143, 177, 110));
    m_btnPlayPause->setGraphicsEffect(m_playBtnGlow);

    auto* btnNext = new QPushButton(QIcon("assets/icons/next.svg"), "", bottomDeck);
    btnNext->setObjectName("iconOnlyBtn");
    btnNext->setFixedSize(32, 32);
    btnNext->setIconSize(QSize(16, 16));
    btnNext->setCursor(Qt::PointingHandCursor);
    btnNext->setToolTip("Следующий трек");

    m_repeatBtn = new QToolButton(bottomDeck);
    m_repeatBtn->setIcon(QIcon("assets/icons/repeat.svg"));
    m_repeatBtn->setIconSize(QSize(15, 15));
    m_repeatBtn->setFixedSize(30, 30);
    m_repeatBtn->setCheckable(true);
    m_repeatBtn->setObjectName("trackActionBtn");
    m_repeatBtn->setCursor(Qt::PointingHandCursor);
    connect(m_repeatBtn, &QToolButton::clicked, this, &MainWindow::onCycleRepeatMode);
    updateRepeatButtonVisual();

    auto* btnStop = new QPushButton(QIcon("assets/icons/stop.svg"), "", bottomDeck);
    btnStop->setObjectName("iconOnlyBtn");
    btnStop->setFixedSize(30, 30);
    btnStop->setIconSize(QSize(15, 15));
    btnStop->setCursor(Qt::PointingHandCursor);
    btnStop->setToolTip("Стоп");

    connect(btnPrev, &QPushButton::clicked, this, &MainWindow::onPrevTrackClicked);
    connect(m_btnPlayPause, &QPushButton::clicked, this, &MainWindow::onPlayPauseClicked);
    connect(btnNext, &QPushButton::clicked, this, &MainWindow::onNextTrackClicked);
    connect(btnStop, &QPushButton::clicked, this, &MainWindow::onStopClicked);

    transportBtnsRow->addWidget(m_deckShuffleBtn);
    transportBtnsRow->addWidget(btnPrev);
    transportBtnsRow->addWidget(m_btnPlayPause);
    transportBtnsRow->addWidget(btnNext);
    transportBtnsRow->addWidget(m_repeatBtn);
    transportBtnsRow->addWidget(btnStop);

    m_visualizer = new VisualizerWidget(bottomDeck);

    centerTransportColumn->addLayout(transportBtnsRow);
    centerTransportColumn->addWidget(m_visualizer);

    m_deckRadioBtn = new QToolButton(bottomDeck);
    m_deckRadioBtn->setIcon(QIcon("assets/icons/radio.svg"));
    m_deckRadioBtn->setIconSize(QSize(17, 17));
    m_deckRadioBtn->setFixedSize(32, 32);
    m_deckRadioBtn->setCursor(Qt::PointingHandCursor);
    m_deckRadioBtn->setObjectName("trackActionBtn");
    m_deckRadioBtn->setToolTip("Запустить радио по текущему треку");
    connect(m_deckRadioBtn, &QToolButton::clicked, this, [this]() {
        if (m_hasCurrentTrack) onStartTrackRadio(m_currentTrack);
    });

    m_deckHeartBtn = new QToolButton(bottomDeck);
    m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_outline.svg"));
    m_deckHeartBtn->setIconSize(QSize(17, 17));
    m_deckHeartBtn->setFixedSize(32, 32);
    m_deckHeartBtn->setCursor(Qt::PointingHandCursor);
    m_deckHeartBtn->setObjectName("trackActionBtn");
    m_deckHeartBtn->setToolTip("ЛКМ — В «Мне нравится» | ПКМ — Выбрать Яндекс или Spotify");
    m_deckHeartBtn->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_deckHeartBtn, &QToolButton::clicked, this, [this]() {
        if (m_hasCurrentTrack) {
            onTrackLikeRequested(m_currentTrack, m_currentTrack.service);
        } else {
            showStatusToast("Сначала выбери трек");
        }
    });
    connect(m_deckHeartBtn, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (m_hasCurrentTrack) onHeartContextMenu(m_currentTrack, m_deckHeartBtn->mapToGlobal(pos));
    });

    m_deckPlusBtn = new QToolButton(bottomDeck);
    m_deckPlusBtn->setIcon(QIcon("assets/icons/plus.svg"));
    m_deckPlusBtn->setIconSize(QSize(17, 17));
    m_deckPlusBtn->setFixedSize(32, 32);
    m_deckPlusBtn->setCursor(Qt::PointingHandCursor);
    m_deckPlusBtn->setObjectName("trackActionBtn");
    m_deckPlusBtn->setToolTip("Добавить текущий трек в плейлист");
    connect(m_deckPlusBtn, &QToolButton::clicked, this, [this]() {
        if (m_hasCurrentTrack) {
            onAddToPlaylistMenu(m_currentTrack, m_deckPlusBtn->mapToGlobal(QPoint(0, -120)));
        } else {
            showStatusToast("Сначала выбери трек");
        }
    });

    m_volumeSlider = new QSlider(Qt::Horizontal, bottomDeck);
    m_volumeSlider->setRange(0, 1000);
    m_volumeSlider->setSingleStep(10);
    m_volumeSlider->setPageStep(50);
    m_volumeSlider->setValue(qBound(0, m_settings.volume, 1000));
    m_volumeSlider->setFixedWidth(125);
    m_volumeSlider->setCursor(Qt::PointingHandCursor);
    m_volumeSlider->setToolTip("Громкость (точная логарифмическая шкала, можно крутить колесо мыши)");
    m_volumeSlider->installEventFilter(this);

    m_volumePctLabel = new QLabel(QString("%1%").arg(qRound(m_settings.volume / 10.0)), bottomDeck);
    m_volumePctLabel->setObjectName("nowPlayingSubLabel");
    m_volumePctLabel->setFixedWidth(36);
    m_volumePctLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    connect(m_volumeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings.volume = val;
        applyLogarithmicVolume(val);
    });

    deckLayout->addWidget(m_nowPlayingCover);
    deckLayout->addLayout(trackInfoLayout, 1);
    deckLayout->addLayout(centerTransportColumn);
    deckLayout->addSpacing(6);
    deckLayout->addWidget(m_deckRadioBtn);
    deckLayout->addWidget(m_deckHeartBtn);
    deckLayout->addWidget(m_deckPlusBtn);
    deckLayout->addSpacing(6);
    deckLayout->addWidget(m_volumeSlider);
    deckLayout->addWidget(m_volumePctLabel);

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

    auto* btnClearLog = new QPushButton("Очистить", m_debugConsolePanel);
    btnClearLog->setCursor(Qt::PointingHandCursor);
    connect(btnClearLog, &QPushButton::clicked, this, [this]() {
        if (m_debugLogView) m_debugLogView->clear();
    });

    auto* btnCloseLog = new QPushButton(QIcon("assets/icons/close.svg"), "", m_debugConsolePanel);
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

    m_backdropDimmer = new QWidget(this);
    m_backdropDimmer->setStyleSheet("background-color: rgba(0, 0, 0, 125); border-radius: 14px;");
    m_dimmerOpacity = new QGraphicsOpacityEffect(m_backdropDimmer);
    m_dimmerOpacity->setOpacity(0.0);
    m_backdropDimmer->setGraphicsEffect(m_dimmerOpacity);
    m_backdropDimmer->hide();

    updateTopProfileBadge();
}

void MainWindow::applyLogarithmicVolume(int sliderVal) {
    int clamped = qBound(0, sliderVal, 1000);
    double t = clamped / 1000.0;
    float perceptualGain = (clamped == 0)
        ? 0.0f
        : static_cast<float>((std::pow(10.0, t * 2.0) - 1.0) / 99.0);
    audio_set_volume(perceptualGain);
    if (m_volumePctLabel) {
        int pct = qRound(t * 100.0);
        m_volumePctLabel->setText(QString("%1%").arg(pct));
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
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
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::updateTopProfileBadge() {
    if (m_topAvatarLabel) {
        m_topAvatarLabel->setPixmap(
            SettingsDialog::createCircularAvatarPixmap(m_settings.userAvatarPath, 30, m_settings.accentColor)
        );
    }
    if (m_topNicknameBtn) {
        m_topNicknameBtn->setText(m_settings.userNickname.isEmpty() ? "Профиль" : m_settings.userNickname);
    }
}

QWidget* MainWindow::createRightEdgeBar() {
    auto* edgeBar = new QWidget(this);
    edgeBar->setObjectName("rightEdgeControlBar");
    edgeBar->setFixedWidth(48);

    auto* layout = new QVBoxLayout(edgeBar);
    layout->setContentsMargins(5, 10, 5, 10);
    layout->setSpacing(10);

    auto makeEdgeButton = [edgeBar](const QString& svgPath, const QString& tooltip, const QString& objName = "edgeBarBtn") {
        auto* btn = new QToolButton(edgeBar);
        btn->setIcon(QIcon(svgPath));
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(36, 36);
        btn->setToolTip(tooltip);
        btn->setObjectName(objName);
        btn->setCursor(Qt::PointingHandCursor);
        return btn;
    };

    auto* btnClose = makeEdgeButton("assets/icons/close.svg", "Закрыть / В трей", "edgeCloseBtn");
    auto* btnMax = makeEdgeButton("assets/icons/maximize.svg", "Развернуть / Восстановить окно");
    auto* btnMin = makeEdgeButton("assets/icons/minimize.svg", "Свернуть на панель задач");
    auto* btnTray = makeEdgeButton("assets/icons/tray.svg", "Свернуть в системный трей Windows 11");

    connect(btnClose, &QToolButton::clicked, this, &QWidget::close);
    connect(btnMax, &QToolButton::clicked, this, &MainWindow::onToggleMaximize);
    connect(btnMin, &QToolButton::clicked, this, &MainWindow::onMinimizeToTaskbar);
    connect(btnTray, &QToolButton::clicked, this, &MainWindow::onMinimizeToTray);

    auto* btnWaveQuick = makeEdgeButton("assets/icons/wave.svg", "Запустить поток «Моя волна»");
    connect(btnWaveQuick, &QToolButton::clicked, this, [this]() { onTriggerWaveStream("All"); });

    m_rightMergeBtn = makeEdgeButton("assets/icons/merge.svg", "Объединить медиатеку (Яндекс + Spotify + Local)");
    m_rightMergeBtn->setCheckable(true);
    connect(m_rightMergeBtn, &QToolButton::toggled, m_mergeLibraryBtn, &QPushButton::setChecked);

    auto* btnDiscord = makeEdgeButton("assets/icons/discord.svg", "Профиль слушателя и Discord Rich Presence");
    connect(btnDiscord, &QToolButton::clicked, this, [this]() { onOpenSettingsModal(3); });

    m_consoleToggleBtn = makeEdgeButton("assets/icons/console.svg", "Консоль живых логов Python / Rust / C++", "edgeConsoleBtn");
    m_consoleToggleBtn->setCheckable(true);
    connect(m_consoleToggleBtn, &QToolButton::clicked, this, &MainWindow::onToggleDebugConsole);

    m_edgeGearBtn = makeEdgeButton("assets/icons/gear.svg", "Открыть настройки Melodia", "edgeGearBtn");
    connect(m_edgeGearBtn, &QToolButton::clicked, this, [this]() { onOpenSettingsModal(0); });

    layout->addWidget(btnClose);
    layout->addWidget(btnMax);
    layout->addWidget(btnMin);
    layout->addWidget(btnTray);
    layout->addSpacing(10);
    layout->addWidget(btnWaveQuick);
    layout->addWidget(m_rightMergeBtn);
    layout->addWidget(btnDiscord);
    layout->addStretch();
    layout->addWidget(m_consoleToggleBtn);
    layout->addWidget(m_edgeGearBtn);

    return edgeBar;
}

void MainWindow::setupSystemTray() {
    m_trayIcon = new QSystemTrayIcon(QIcon("assets/app_icon.ico"), this);
    m_trayIcon->setToolTip("Melodia (Мелодия) v3.1");

    auto* trayMenu = new QMenu(this);
    auto* actShow = trayMenu->addAction(QIcon("assets/app_icon.ico"), "Открыть Melodia");
    auto* actWave = trayMenu->addAction(QIcon("assets/icons/wave.svg"), "Запустить «Мою волну»");
    trayMenu->addSeparator();
    auto* actPlayPause = trayMenu->addAction(QIcon("assets/icons/play.svg"), "Play / Pause");
    auto* actNext = trayMenu->addAction(QIcon("assets/icons/next.svg"), "Следующий трек");
    auto* actPrev = trayMenu->addAction(QIcon("assets/icons/prev.svg"), "Предыдущий трек");
    trayMenu->addSeparator();
    auto* actSettings = trayMenu->addAction(QIcon("assets/icons/gear.svg"), "Настройки Melodia...");
    trayMenu->addSeparator();
    auto* actQuit = trayMenu->addAction(QIcon("assets/icons/close.svg"), "Полный выход");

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
        t.durationMs = d.contains("duration_ms") ? d["duration_ms"].cast<uint64_t>() : 0;
        t.likedYm = d.contains("liked_ym") ? d["liked_ym"].cast<bool>() : false;
        t.likedSp = d.contains("liked_sp") ? d["liked_sp"].cast<bool>() : false;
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
    d["duration_ms"] = t.durationMs;
    d["liked_ym"] = t.likedYm;
    d["liked_sp"] = t.likedSp;
    return d;
}

void MainWindow::populateTrackList(const QList<TrackItemData>& tracks, const QString& headerCaption) {
    if (!headerCaption.isEmpty() && m_trackListHeaderLabel) {
        m_trackListHeaderLabel->setText(headerCaption);
    }

    m_trackListWidget->setUpdatesEnabled(false);
    m_trackListWidget->clear();
    int activeRow = -1;

    for (int i = 0; i < tracks.size(); ++i) {
        const TrackItemData& t = tracks[i];
        auto* item = new QListWidgetItem(m_trackListWidget);
        item->setSizeHint(QSize(0, 56));

        auto* rowWidget = new TrackRowWidget(t, m_settings.accentColor, m_effectiveTextColor, m_trackListWidget);
        bool isCurrent = m_hasCurrentTrack &&
            ((!t.trackId.isEmpty() && t.trackId == m_currentTrack.trackId) ||
             (t.title == m_currentTrack.title && t.artist == m_currentTrack.artist && t.service == m_currentTrack.service));

        if (isCurrent) {
            rowWidget->setPlaybackState(true, m_isPaused, m_settings.accentColor, m_effectiveTextColor);
            activeRow = i;
        }

        connect(rowWidget, &TrackRowWidget::likeClicked, this, &MainWindow::onTrackLikeRequested);
        connect(rowWidget, &TrackRowWidget::heartContextMenuRequested, this, &MainWindow::onHeartContextMenu);
        connect(rowWidget, &TrackRowWidget::addToPlaylistMenuRequested, this, &MainWindow::onAddToPlaylistMenu);
        connect(rowWidget, &TrackRowWidget::radioRequested, this, &MainWindow::onStartTrackRadio);

        m_trackListWidget->addItem(item);
        m_trackListWidget->setItemWidget(item, rowWidget);
    }

    if (activeRow >= 0) {
        m_trackListWidget->blockSignals(true);
        m_trackListWidget->setCurrentRow(activeRow);
        m_trackListWidget->blockSignals(false);
    }

    m_trackListWidget->setUpdatesEnabled(true);

    if (m_emptyStateWidget) {
        bool isEmpty = tracks.isEmpty();
        m_trackListWidget->setVisible(!isEmpty);
        m_emptyStateWidget->setVisible(isEmpty);
    }

    animateTrackListTransition();
}

void MainWindow::animateTrackListTransition() {
    if (!m_trackListWidget || !m_trackListWidget->viewport()) return;
    if (m_trackListWidget->viewport()->graphicsEffect() != nullptr) {
        m_trackListWidget->viewport()->setGraphicsEffect(nullptr);
    }
    m_trackListWidget->viewport()->update();
}

void MainWindow::updateActiveTrackVisuals() {
    for (int i = 0; i < m_trackListWidget->count(); ++i) {
        QListWidgetItem* item = m_trackListWidget->item(i);
        if (auto* w = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(item))) {
            const TrackItemData& td = w->trackData();
            bool isCurrent = m_hasCurrentTrack &&
                ((!td.trackId.isEmpty() && td.trackId == m_currentTrack.trackId) ||
                 (td.title == m_currentTrack.title && td.artist == m_currentTrack.artist && td.service == m_currentTrack.service));
            w->setPlaybackState(isCurrent, m_isPaused, m_settings.accentColor, m_effectiveTextColor);
            if (isCurrent) {
                m_trackListWidget->blockSignals(true);
                m_trackListWidget->setCurrentRow(i);
                m_trackListWidget->blockSignals(false);
            }
        }
    }

    if (m_btnPlayPause) {
        bool playingOrBuffering = m_hasCurrentTrack && !m_isPaused && (audio_is_playing() || m_isLoadingTrack.load());
        m_btnPlayPause->setIcon(QIcon(createTintedPlayPauseIcon(playingOrBuffering, m_settings.accentColor)));
    }
}

void MainWindow::setPlaybackStatusText(const QString& text) {
    if (m_playbackStatusLabel && m_playbackStatusLabel->text() != text) {
        m_playbackStatusLabel->setText(text);
    }
}

// ==================== ТАЙМЕР ДВИЖКА (160 МС) И АВТОПЕРЕКЛЮЧЕНИЕ ====================

void MainWindow::onEngineStateTick() {
    uint32_t rustState = audio_get_state(); // 0=Idle, 1=Buffering, 2=Playing, 3=Paused, 4=Finished, 5=Error
    bool rustPlayingNow = (rustState == 2) || audio_is_playing();
    uint64_t rustPosMs = audio_get_position_ms();
    qint64 nowMs = QDateTime::currentMSecsSinceEpoch();

    if (m_hasCurrentTrack && rustPlayingNow && !m_isPaused) {
        if (m_visualizer) {
            m_visualizer->updateSpectrum();
        }
        m_animPhase += 0.45f;
        int curRow = m_trackListWidget->currentRow();
        if (curRow >= 0 && curRow < m_trackListWidget->count()) {
            if (auto* w = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(m_trackListWidget->item(curRow)))) {
                if (w->isCurrentTrack()) {
                    w->setEqualizerPhase(m_animPhase);
                }
            }
        }
    } else if (m_visualizer && m_lastRustState == 2) {
        m_visualizer->clearSpectrum();
    }

    if (m_debugConsolePanel && m_debugConsolePanel->isVisible()) {
        if (++m_logPollCounter >= 5) {
            m_logPollCounter = 0;
            pollPythonDebugLogs();
        }
    }

    if (m_isLoadingTrack.load()) {
        if (rustState == 1) {
            setPlaybackStatusText("Буферизация...");
        } else if (rustState == 2 || (rustPlayingNow && rustPosMs > 0)) {
            m_isLoadingTrack.store(false);
            m_hasStartedPlaying = true;
            m_trackStartTimestampMs = nowMs;
            setPlaybackStatusText("Воспроизведение");
            m_nowPlayingServiceBadge->setText(
                QString("%1  •  %2").arg(m_currentTrack.artist, m_currentTrack.service)
            );
            updateActiveTrackVisuals();
        } else if (rustState == 5) {
            m_isLoadingTrack.store(false);
            m_hasStartedPlaying = false;
            setPlaybackStatusText("Ошибка сети");
            m_nowPlayingServiceBadge->setText(QString("Ошибка потока • %1").arg(m_currentTrack.artist));
            showStatusToast("Ошибка сети или декодирования аудиопотока");
            updateActiveTrackVisuals();
        } else if (m_loadingStartTimestampMs > 0 && (nowMs - m_loadingStartTimestampMs > 22000)) {
            m_isLoadingTrack.store(false);
            setPlaybackStatusText("Ошибка сети");
            showStatusToast("Превышено время ожидания аудиопотока");
            updateActiveTrackVisuals();
        }
        m_lastRustState = rustState;
        return;
    }

    if (m_hasCurrentTrack && m_hasStartedPlaying && !m_isPaused) {
        if (rustState == 4) {
            m_hasStartedPlaying = false;
            m_lastRustState = rustState;
            onTrackFinishedAutoAdvance();
            return;
        }
        if (rustState == 5) {
            m_hasStartedPlaying = false;
            setPlaybackStatusText("Ошибка сети");
            showStatusToast("Поток прерван из-за ошибки сети");
            updateActiveTrackVisuals();
        } else if (rustState == 2) {
            setPlaybackStatusText("Воспроизведение");

            // Предзагрузка следующего трека (512 КБ в LocalStreamProxy), когда до конца остаётся <= 15 секунд
            uint64_t totalDurMs = audio_get_duration_ms();
            if (totalDurMs == 0) {
                totalDurMs = m_currentTrack.durationMs;
            }
            if (!m_nextTrackPrefetched && totalDurMs > 18000 && rustPosMs > 0 && totalDurMs > rustPosMs) {
                uint64_t remainingMs = totalDurMs - rustPosMs;
                if (remainingMs <= 15000) {
                    m_nextTrackPrefetched = true;
                    int targetRow = computeNextTrackRow();
                    if (targetRow >= 0) {
                        prefetchTrackAtRow(targetRow);
                    }
                }
            }
        }
    }

    m_lastRustState = rustState;
}

int MainWindow::computeNextTrackRow() {
    int count = m_trackListWidget->count();
    if (count == 0) return -1;

    int curRow = m_trackListWidget->currentRow();
    if (curRow < 0) curRow = 0;

    // Режим 2: Повтор текущего трека
    if (m_settings.repeatMode == 2) {
        return curRow;
    }

    // Режим Shuffle: выбираем случайный трек (отличный от текущего) и запоминаем его для бесшовного перехода
    if (m_settings.shuffleEnabled && count > 1) {
        if (m_plannedShuffleNextRow >= 0 && m_plannedShuffleNextRow < count && m_plannedShuffleNextRow != curRow) {
            return m_plannedShuffleNextRow;
        }
        int candidate = QRandomGenerator::global()->bounded(count);
        if (candidate == curRow) {
            candidate = (curRow + 1) % count;
        }
        m_plannedShuffleNextRow = candidate;
        return candidate;
    }

    int nextRow = curRow + 1;
    if (nextRow >= count) {
        if (m_settings.repeatMode == 1) {
            return 0;
        }
        return -1;
    }
    return nextRow;
}

void MainWindow::onTrackFinishedAutoAdvance() {
    int count = m_trackListWidget->count();
    if (count == 0) {
        setPlaybackStatusText("Ожидание");
        return;
    }

    int nextRow = computeNextTrackRow();
    m_plannedShuffleNextRow = -1;

    if (nextRow < 0) {
        if (m_activeService == "Wave") {
            loadServiceData("Wave", m_activePlaylistId);
            return;
        }
        m_isPaused = false;
        setPlaybackStatusText("Завершено");
        updateActiveTrackVisuals();
        return;
    }

    playTrackAtRow(nextRow);
}

// ==================== НАВИГАЦИЯ ПО РАЗДЕЛАМ И «МОЕЙ ВОЛНЕ» ====================

void MainWindow::animateTopTabIndicator(QWidget* targetTab) {
    if (!m_topTabIndicator || !m_topGlassBar || !targetTab) return;
    QPoint topLeft = targetTab->mapTo(m_topGlassBar, QPoint(0, 0));
    int w = qMax(24, targetTab->width() - 16);
    int x = topLeft.x() + (targetTab->width() - w) / 2;
    int y = m_topGlassBar->height() - 4;
    QRect endRect(x, y, w, 3);

    if (!m_topTabIndicator->isVisible() || m_topTabIndicator->width() <= 0) {
        m_topTabIndicator->setGeometry(endRect);
        m_topTabIndicator->show();
        m_topTabIndicator->raise();
        return;
    }

    auto* anim = new QPropertyAnimation(m_topTabIndicator, "geometry", this);
    anim->setDuration(200);
    anim->setStartValue(m_topTabIndicator->geometry());
    anim->setEndValue(endRect);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    m_topTabIndicator->show();
    m_topTabIndicator->raise();
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void MainWindow::onSelectServiceTab(const QString& service) {
    m_activeService = service;
    m_isMergedLibrary = false;

    m_mergeLibraryBtn->blockSignals(true);
    m_mergeLibraryBtn->setChecked(false);
    m_mergeLibraryBtn->blockSignals(false);
    m_rightMergeBtn->blockSignals(true);
    m_rightMergeBtn->setChecked(false);
    m_rightMergeBtn->blockSignals(false);

    m_tabYandexBtn->setChecked(service == "Yandex");
    m_tabSpotifyBtn->setChecked(service == "Spotify");
    m_tabLocalBtn->setChecked(service == "Local");

    QWidget* activeBtn = (service == "Spotify")
        ? m_tabSpotifyBtn
        : (service == "Local" ? m_tabLocalBtn : m_tabYandexBtn);
    animateTopTabIndicator(activeBtn);

    QString defaultPl = (service == "Local") ? "all_local" : "liked";
    loadServiceData(service, defaultPl);
}

void MainWindow::onTriggerWaveStream(const QString& waveFilter) {
    m_activeService = "Wave";
    m_isMergedLibrary = false;
    m_tabYandexBtn->setChecked(false);
    m_tabSpotifyBtn->setChecked(false);
    m_tabLocalBtn->setChecked(false);
    if (m_topTabIndicator) m_topTabIndicator->hide();

    QString plId = (waveFilter == "Yandex")
        ? "wave_ym"
        : (waveFilter == "Spotify" ? "wave_sp" : "wave_all");
    appendDebugLog(QString("[UI] Запуск 'Моей волны': filter=%1").arg(waveFilter));
    loadServiceData("Wave", plId);
}

void MainWindow::onToggleMergeLibrary(bool merged) {
    m_isMergedLibrary = merged;
    m_rightMergeBtn->blockSignals(true);
    m_rightMergeBtn->setChecked(merged);
    m_rightMergeBtn->blockSignals(false);

    if (merged) {
        m_tabYandexBtn->setChecked(false);
        m_tabSpotifyBtn->setChecked(false);
        m_tabLocalBtn->setChecked(false);
        animateTopTabIndicator(m_mergeLibraryBtn);
        loadServiceData("Merged", "merged_all");
    } else {
        onSelectServiceTab(m_activeService);
    }
}

void MainWindow::onToggleDeckShuffle(bool checked) {
    m_settings.shuffleEnabled = checked;
    m_plannedShuffleNextRow = -1;
    m_nextTrackPrefetched = false;
    if (m_deckShuffleBtn && m_deckShuffleBtn->isChecked() != checked) {
        m_deckShuffleBtn->blockSignals(true);
        m_deckShuffleBtn->setChecked(checked);
        m_deckShuffleBtn->blockSignals(false);
    }
    if (checked) {
        onSmartShuffleClicked();
    } else {
        showStatusToast("Перемешивание выключено");
    }
}

void MainWindow::onCycleRepeatMode() {
    m_settings.repeatMode = (m_settings.repeatMode + 1) % 3;
    m_plannedShuffleNextRow = -1;
    m_nextTrackPrefetched = false;
    updateRepeatButtonVisual();
    if (m_settings.repeatMode == 0) {
        showStatusToast("Повтор: Выключен");
    } else if (m_settings.repeatMode == 1) {
        showStatusToast("Повтор: Весь плейлист");
    } else {
        showStatusToast("Повтор: Текущий трек");
    }
}

void MainWindow::updateRepeatButtonVisual() {
    if (!m_repeatBtn) return;
    if (m_settings.repeatMode == 0) {
        m_repeatBtn->setIcon(QIcon("assets/icons/repeat.svg"));
        m_repeatBtn->setChecked(false);
        m_repeatBtn->setToolTip("Повтор: Выкл (нажмите для повтора плейлиста)");
    } else if (m_settings.repeatMode == 1) {
        m_repeatBtn->setIcon(QIcon("assets/icons/repeat.svg"));
        m_repeatBtn->setChecked(true);
        m_repeatBtn->setToolTip("Повтор: Весь плейлист (нажмите для повтора одного трека)");
    } else {
        m_repeatBtn->setIcon(QIcon("assets/icons/repeat_one.svg"));
        m_repeatBtn->setChecked(true);
        m_repeatBtn->setToolTip("Повтор: Один трек (нажмите чтобы выключить)");
    }
}

void MainWindow::onToggleDebugConsole() {
    if (!m_debugConsolePanel) return;
    bool nextVis = !m_debugConsolePanel->isVisible();
    if (m_consoleToggleBtn) m_consoleToggleBtn->setChecked(nextVis);
    if (nextVis) {
        pollPythonDebugLogs();
        int x = width() - m_debugConsolePanel->width() - 66;
        int y = height() - m_debugConsolePanel->height() - 134;
        m_debugConsolePanel->move(qMax(16, x), qMax(64, y));
        m_debugConsolePanel->show();
        m_debugConsolePanel->raise();
    } else {
        m_debugConsolePanel->hide();
    }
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
            showStatusToast("Очередь перемешана без повторов исполнителей подряд");
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::refreshSidebarPlaylistsAsync() {
    struct PlEntry { QString id; QString title; QString service; };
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
                    QString::fromStdString(py::str(d["service"]).cast<std::string>())
                });
            }
        } catch (const std::exception& e) {
            qWarning("Ошибка обновления плейлистов: %s", e.what());
            return;
        }

        QMetaObject::invokeMethod(this, [this, entries, plReqId]() {
            if (plReqId != m_playlistRequestId.load()) return;
            m_playlistWidget->setUpdatesEnabled(false);
            m_playlistWidget->clear();
            for (const auto& e : entries) {
                auto* plItem = new QListWidgetItem(e.title);
                plItem->setToolTip(e.title);
                plItem->setData(Qt::UserRole, e.id);
                plItem->setData(Qt::UserRole + 1, e.service);
                m_playlistWidget->addItem(plItem);
            }
            m_playlistWidget->setUpdatesEnabled(true);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::loadServiceData(const QString& service, const QString& playlistId) {
    m_activePlaylistId = playlistId;
    refreshSidebarPlaylistsAsync();

    const uint64_t viewReqId = ++m_viewRequestId;

    if (service == "Wave") {
        m_trackListHeaderLabel->setText("Моя волна — подбираем поток...");
        QString filter = (playlistId == "wave_ym") ? "Yandex" : (playlistId == "wave_sp" ? "Spotify" : "All");

        std::thread([this, filter, viewReqId]() {
            QList<TrackItemData> parsed;
            try {
                py::gil_scoped_acquire acquire;
                if (!m_pyServiceManager) return;
                py::list waveTracks = m_pyServiceManager.attr("get_my_wave_recommendations")(filter.toStdString());
                parsed = parsePyTrackList(waveTracks);
            } catch (const std::exception& e) {
                qWarning("Ошибка загрузки Моей волны: %s", e.what());
                return;
            }
            QMetaObject::invokeMethod(this, [this, parsed, filter, viewReqId]() {
                if (viewReqId != m_viewRequestId.load()) return;
                populateTrackList(parsed, QString("Моя волна • %1").arg(filter));
                if (!parsed.isEmpty()) {
                    playTrackAtRow(0);
                } else {
                    showStatusToast("Войдите в Яндекс Музыку или Spotify, чтобы запустить Мою волну");
                }
            }, Qt::QueuedConnection);
        }).detach();
        return;
    }

    QString yandexToken = m_settings.yandexToken;
    QString spId = m_settings.spotifyClientId;
    QString spSec = m_settings.spotifyClientSecret;

    std::thread([this, service, playlistId, yandexToken, spId, spSec, viewReqId]() {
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

        QMetaObject::invokeMethod(this, [this, service, parsed, viewReqId]() {
            if (viewReqId != m_viewRequestId.load()) return;
            QString sectionTitle = (service == "Yandex") ? "Яндекс Музыка"
                : (service == "Spotify" ? "Spotify"
                : (service == "Merged" ? "Объединённая медиатека" : "Локальные файлы"));
            populateTrackList(parsed, QString("%1 (%2)").arg(sectionTitle).arg(parsed.size()));
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onPlaylistClicked(QListWidgetItem* item) {
    if (!item) return;
    QString playlistId = item->data(Qt::UserRole).toString();
    QString srv = item->data(Qt::UserRole + 1).toString();
    QMetaObject::invokeMethod(this, [this, srv, playlistId]() {
        loadServiceData(srv, playlistId);
    }, Qt::QueuedConnection);
}

// ==================== ГЛОБАЛЬНЫЙ ПОИСК В ФОНОВОМ ПОТОКЕ ====================

void MainWindow::onSearchTextEdited(const QString& query) {
    for (int i = 0; i < m_trackListWidget->count(); ++i) {
        QListWidgetItem* item = m_trackListWidget->item(i);
        if (auto* w = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(item))) {
            const TrackItemData& td = w->trackData();
            bool match = query.isEmpty()
                || td.title.contains(query, Qt::CaseInsensitive)
                || td.artist.contains(query, Qt::CaseInsensitive)
                || td.genre.contains(query, Qt::CaseInsensitive);
            item->setHidden(!match);
        }
    }

    if (query.trimmed().length() >= 3) {
        m_searchDebounceTimer->start();
    } else if (query.trimmed().isEmpty()) {
        m_searchDebounceTimer->stop();
        loadServiceData(m_isMergedLibrary ? "Merged" : m_activeService, m_activePlaylistId);
    }
}

void MainWindow::onTriggerGlobalSearch() {
    m_searchDebounceTimer->stop();
    QString query = m_searchEdit->text().trimmed();
    if (query.isEmpty()) {
        loadServiceData(m_isMergedLibrary ? "Merged" : m_activeService, m_activePlaylistId);
        return;
    }

    QString scope = m_searchScopeCombo->currentData().toString();
    m_trackListHeaderLabel->setText(QString("Ищу «%1»...").arg(query));

    const uint64_t viewReqId = ++m_viewRequestId;

    std::thread([this, query, scope, viewReqId]() {
        QList<TrackItemData> parsed;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            py::list results = m_pyServiceManager.attr("global_search")(
                query.toStdString(), scope.toStdString()
            );
            parsed = parsePyTrackList(results);
        } catch (const std::exception& e) {
            qWarning("Ошибка глобального поиска: %s", e.what());
            return;
        }

        QMetaObject::invokeMethod(this, [this, parsed, query, viewReqId]() {
            if (viewReqId != m_viewRequestId.load()) return;
            populateTrackList(parsed, QString("Результаты по запросу «%1» (%2)").arg(query).arg(parsed.size()));
        }, Qt::QueuedConnection);
    }).detach();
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
            for (int i = 0; i < m_trackListWidget->count(); ++i) {
                if (auto* w = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(m_trackListWidget->item(i)))) {
                    if (w->trackData().trackId == track.trackId ||
                        (w->trackData().title == track.title && w->trackData().artist == track.artist)) {
                        w->setLikedState(likedYm, likedSp);
                    }
                }
            }
            if (m_hasCurrentTrack &&
                (m_currentTrack.trackId == track.trackId ||
                 (m_currentTrack.title == track.title && m_currentTrack.artist == track.artist))) {
                m_currentTrack.likedYm = likedYm;
                m_currentTrack.likedSp = likedSp;
                if (likedYm && likedSp) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_both.svg"));
                else if (likedYm) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_ym.svg"));
                else if (likedSp) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_sp.svg"));
                else m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_outline.svg"));
            }

            showStatusToast(msg);
            refreshSidebarPlaylistsAsync();

            if (m_activePlaylistId == "liked" || m_activePlaylistId == "merged_liked") {
                loadServiceData(m_isMergedLibrary ? "Merged" : m_activeService, m_activePlaylistId);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onHeartContextMenu(const TrackItemData& track, const QPoint& globalPos) {
    QMenu menu(this);

    QAction* actYm = menu.addAction(
        track.likedYm ? "Удалить из «Мне нравится» (Яндекс)" : "В «Мне нравится» (Яндекс)"
    );
    QAction* actSp = menu.addAction(
        track.likedSp ? "Удалить из «Любимые треки» (Spotify)" : "В «Любимые треки» (Spotify)"
    );
    menu.addSeparator();
    QAction* actBoth = menu.addAction("Добавить сразу в оба сервиса");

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
                showStatusToast(QString("Ошибка чтения плейлистов: %1").arg(errStr));
                return;
            }

            QMenu menu(this);
            QAction* ymHeader = menu.addAction("Плейлисты Яндекс Музыки");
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

            QAction* actNewYm = menu.addAction("   ＋ Новый плейлист (Яндекс)...");
            connect(actNewYm, &QAction::triggered, this, [this, track]() {
                bool ok = false;
                QString name = QInputDialog::getText(
                    this, "Новый плейлист (Яндекс Музыка)", "Название плейлиста:", QLineEdit::Normal, "", &ok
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

            QAction* spHeader = menu.addAction("Плейлисты Spotify");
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

            QAction* actNewSp = menu.addAction("   ＋ Новый плейлист (Spotify)...");
            connect(actNewSp, &QAction::triggered, this, [this, track]() {
                bool ok = false;
                QString name = QInputDialog::getText(
                    this, "Новый плейлист (Spotify)", "Название плейлиста:", QLineEdit::Normal, "", &ok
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

            menu.exec(globalPos);
        }, Qt::QueuedConnection);
    }).detach();
}

// ==================== РАДИО ПО ТРЕКУ И КОНТЕКСТНОЕ МЕНЮ ====================

void MainWindow::onStartTrackRadio(const TrackItemData& track) {
    m_trackListHeaderLabel->setText(QString("Радио по треку «%1» — подбираем...").arg(track.title));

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
            showStatusToast(QString("Запущено радио по треку «%1»").arg(track.title));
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
    QAction* actPlay = menu.addAction("Воспроизвести");
    QAction* actRadio = menu.addAction("Запустить радио по треку");
    menu.addSeparator();
    QAction* actLikeYm = menu.addAction("В «Мне нравится» (Яндекс)");
    QAction* actLikeSp = menu.addAction("В «Любимые треки» (Spotify)");
    QAction* actAddPl = menu.addAction("Добавить в плейлист...");

    QAction* chosen = menu.exec(m_trackListWidget->viewport()->mapToGlobal(pos));
    if (chosen == actPlay) playTrackAtRow(row);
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
    if (m_hasCurrentTrack && !m_isLoadingTrack.load() &&
        clickedTrack.trackId == m_currentTrack.trackId &&
        clickedTrack.title == m_currentTrack.title &&
        audio_is_playing()) {
        onPlayPauseClicked();
        return;
    }

    playTrackAtRow(row);
}

void MainWindow::prefetchTrackAtRow(int targetRow) {
    if (targetRow < 0 || targetRow >= m_trackListWidget->count()) return;

    QListWidgetItem* nextItem = m_trackListWidget->item(targetRow);
    auto* nextWidget = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(nextItem));
    if (!nextWidget) return;

    TrackItemData nextTr = nextWidget->trackData();
    if (nextTr.url.isEmpty()) return;

    appendDebugLog(QString("[PreFetch] Старт предзагрузки за 15с: %1 — %2").arg(nextTr.artist, nextTr.title));

    std::thread([this, targetRow, nextTr]() {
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
            QMetaObject::invokeMethod(this, [this, targetRow, warmedUrl]() {
                m_prefetchedRow = targetRow;
                m_prefetchedUrl = warmedUrl;
                appendDebugLog(QString("[PreFetch] Поток прогрет (512 КБ в RAM): row=%1 -> %2").arg(targetRow).arg(warmedUrl));
            }, Qt::QueuedConnection);
        }
    }).detach();
}

void MainWindow::prefetchNextTrackInQueue(int currentRow) {
    int nextRow = currentRow + 1;
    if (nextRow < 0 || nextRow >= m_trackListWidget->count()) return;
    prefetchTrackAtRow(nextRow);
}

void MainWindow::playTrackAtRow(int row) {
    if (row < 0 || row >= m_trackListWidget->count()) return;

    QListWidgetItem* item = m_trackListWidget->item(row);
    auto* rowWidget = qobject_cast<TrackRowWidget*>(m_trackListWidget->itemWidget(item));
    if (!rowWidget) return;

    TrackItemData tr = rowWidget->trackData();
    if (m_prefetchedRow == row && !m_prefetchedUrl.isEmpty()) {
        tr.url = m_prefetchedUrl;
        appendDebugLog(QString("[Gapless] Мгновенный запуск предзагруженного трека: %1").arg(tr.title));
    }

    m_prefetchedRow = -1;
    m_prefetchedUrl.clear();
    m_nextTrackPrefetched = false;
    m_plannedShuffleNextRow = -1;

    m_currentTrack = tr;
    m_hasCurrentTrack = true;
    m_isPaused = false;

    m_isLoadingTrack.store(true);
    m_hasStartedPlaying = false;
    m_loadingStartTimestampMs = QDateTime::currentMSecsSinceEpoch();
    m_trackStartTimestampMs = 0;

    uint64_t reqId = ++m_playRequestId;

    setPlaybackStatusText("Загрузка потока...");
    m_nowPlayingTitle->setText(tr.title);
    m_nowPlayingServiceBadge->setText(QString("Загрузка потока • %1 (%2)...").arg(tr.artist, tr.service));

    if (!tr.coverPath.isEmpty() && QFile::exists(tr.coverPath)) {
        QPixmap src(tr.coverPath);
        if (!src.isNull()) {
            QPixmap rounded(46, 46);
            rounded.fill(Qt::transparent);
            QPainter p(&rounded);
            p.setRenderHint(QPainter::Antialiasing);
            QPainterPath clip;
            clip.addRoundedRect(0, 0, 46, 46, 7, 7);
            p.setClipPath(clip);
            p.drawPixmap(0, 0, src.scaled(46, 46, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
            m_nowPlayingCover->setPixmap(rounded);
        }
    } else {
        m_nowPlayingCover->setPixmap(QPixmap());
        m_nowPlayingCover->setText("♪");
    }

    if (tr.likedYm && tr.likedSp) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_both.svg"));
    else if (tr.likedYm) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_ym.svg"));
    else if (tr.likedSp) m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_sp.svg"));
    else m_deckHeartBtn->setIcon(QIcon("assets/icons/heart_outline.svg"));

    updateActiveTrackVisuals();
    prefetchNextTrackInQueue(row);

    std::thread([this, tr, reqId]() {
        QString playableUrl = tr.url;
        try {
            py::gil_scoped_acquire acquire;
            if (m_pyServiceManager) {
                std::string resolved = m_pyServiceManager.attr("resolve_direct_stream")(
                    tr.url.toStdString()
                ).cast<std::string>();
                playableUrl = QString::fromStdString(resolved);
            }
        } catch (const std::exception& e) {
            qWarning("Ошибка резолвинга потока: %s", e.what());
        }

        if (reqId != m_playRequestId.load()) {
            return;
        }

        if (playableUrl.isEmpty()) {
            QMetaObject::invokeMethod(this, [this, tr, reqId]() {
                if (reqId != m_playRequestId.load()) return;
                m_isLoadingTrack.store(false);
                setPlaybackStatusText("Ошибка сети");
                m_nowPlayingServiceBadge->setText(QString("Поток недоступен • %1").arg(tr.artist));
                appendDebugLog(QString("[Player] Не удалось получить поток для: %1 - %2").arg(tr.artist, tr.title));
                pollPythonDebugLogs();
                showStatusToast("Не удалось получить аудиопоток (проверьте авторизацию или лог)");
                updateActiveTrackVisuals();
            }, Qt::QueuedConnection);
            return;
        }

        QMetaObject::invokeMethod(this, [this, playableUrl]() {
            setPlaybackStatusText("Буферизация...");
            appendDebugLog(QString("[RustAudio] audio_play -> %1").arg(playableUrl));
        }, Qt::QueuedConnection);

        audio_play(playableUrl.toUtf8().constData());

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
            m_nowPlayingTitle->setText(tr.title);
            m_nowPlayingServiceBadge->setText(QString("%1  •  %2").arg(tr.artist, tr.service));
            updateActiveTrackVisuals();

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
    fade->setDuration(220);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);

    auto* slide = new QPropertyAnimation(m_toastLabel, "geometry", group);
    slide->setDuration(220);
    slide->setStartValue(startRect);
    slide->setEndValue(endRect);
    slide->setEasingCurve(QEasingCurve::OutCubic);

    group->addAnimation(fade);
    group->addAnimation(slide);
    group->start(QAbstractAnimation::DeleteWhenStopped);

    m_toastHideTimer->start();
}

void MainWindow::onPlayPauseClicked() {
    if (!m_hasCurrentTrack || (!audio_is_playing() && !m_isLoadingTrack.load())) {
        int row = m_trackListWidget->currentRow();
        if (row < 0 && m_trackListWidget->count() > 0) row = 0;
        if (row >= 0) {
            playTrackAtRow(row);
        }
        return;
    }

    m_isPaused = audio_toggle_pause();
    setPlaybackStatusText(m_isPaused ? "Пауза" : "Воспроизведение");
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
    m_playRequestId.fetch_add(1);
    m_isLoadingTrack.store(false);
    m_hasStartedPlaying = false;
    m_isPaused = false;
    m_hasCurrentTrack = false;

    audio_stop();
    if (m_visualizer) m_visualizer->clearSpectrum();
    setPlaybackStatusText("Ожидание");
    m_nowPlayingTitle->setText("Ничего не играет");
    m_nowPlayingServiceBadge->setText("Выбери трек");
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
    int count = m_trackListWidget->count();
    if (count == 0) return;
    int nextRow = m_trackListWidget->currentRow() + 1;
    if (nextRow >= count) {
        if (m_activeService == "Wave") {
            loadServiceData("Wave", m_activePlaylistId);
            return;
        }
        nextRow = 0;
    }
    playTrackAtRow(nextRow);
}

void MainWindow::onPrevTrackClicked() {
    int count = m_trackListWidget->count();
    if (count == 0) return;
    if (audio_get_position_ms() > 3500 && m_trackListWidget->currentRow() >= 0) {
        playTrackAtRow(m_trackListWidget->currentRow());
        return;
    }
    int prevRow = m_trackListWidget->currentRow() - 1;
    if (prevRow < 0) prevRow = count - 1;
    playTrackAtRow(prevRow);
}

void MainWindow::onOpenSettingsModal(int initialTab) {
    m_backdropDimmer->setGeometry(rect());
    m_backdropDimmer->show();
    m_backdropDimmer->raise();

    auto* fadeIn = new QPropertyAnimation(m_dimmerOpacity, "opacity", this);
    fadeIn->setDuration(200);
    fadeIn->setStartValue(0.0);
    fadeIn->setEndValue(1.0);
    fadeIn->start(QAbstractAnimation::DeleteWhenStopped);

    SettingsDialog dlg(&m_settings, m_loadedFontFamilies, this, initialTab);
    connect(&dlg, &SettingsDialog::appearanceChanged, this, &MainWindow::applyVisualCustomization);
    connect(&dlg, &SettingsDialog::windowOpacityChanged, this, &MainWindow::onWindowOpacityChanged);
    connect(&dlg, &SettingsDialog::windowOpacitySaved, this, &MainWindow::saveSettingsToDisk);
    connect(&dlg, &SettingsDialog::windowResolutionChanged, this, &MainWindow::onWindowResolutionChanged);
    connect(&dlg, &SettingsDialog::reloadPluginsRequested, this, &MainWindow::onReloadPluginsRequested);
    connect(&dlg, &SettingsDialog::eqChanged, this, &MainWindow::onEqUpdated);
    connect(&dlg, &SettingsDialog::eq10BandChanged, this, &MainWindow::onEq10BandUpdated);
    connect(&dlg, &SettingsDialog::userProfileChanged, this, [this]() {
        updateTopProfileBadge();
        saveSettingsToDisk();
        showStatusToast(QString("Профиль «%1» обновлён").arg(m_settings.userNickname));
    });
    connect(&dlg, &SettingsDialog::yandexAuthRequested, this, [this, &dlg](const QString& token) {
        onYandexAuth(token);
        dlg.setAuthStatusText("Аккаунт Яндекс Музыки синхронизирован!");
    });
    connect(&dlg, &SettingsDialog::yandexBrowserLoginRequested, this, &MainWindow::onYandexBrowserLogin);
    connect(&dlg, &SettingsDialog::spotifyAuthRequested, this, [this, &dlg](const QString& cid, const QString& sec) {
        onSpotifyAuth(cid, sec);
        dlg.setAuthStatusText("Режим Spotify обновлён!");
    });
    connect(&dlg, &SettingsDialog::discordConfigChanged, this, [this, &dlg](bool enabled, const QString& clientId) {
        onDiscordConfigUpdated(enabled, clientId);
        dlg.setAuthStatusText(
            enabled
                ? QString("Discord Rich Presence перезапущен (ID: %1)").arg(clientId)
                : "Discord Rich Presence отключен"
        );
    });

    dlg.exec();

    auto* fadeOut = new QPropertyAnimation(m_dimmerOpacity, "opacity", this);
    fadeOut->setDuration(180);
    fadeOut->setStartValue(m_dimmerOpacity->opacity());
    fadeOut->setEndValue(0.0);
    connect(fadeOut, &QPropertyAnimation::finished, m_backdropDimmer, &QWidget::hide);
    fadeOut->start(QAbstractAnimation::DeleteWhenStopped);

    saveSettingsToDisk();
}

void MainWindow::onWindowOpacityChanged(int opacity) {
    m_settings.windowOpacity = qBound(0, opacity, 100);
    setUpdatesEnabled(false);
    applyWin11DwmAttributes();
    setUpdatesEnabled(true);
    update();
}

void MainWindow::onWindowResolutionChanged(int width, int height) {
    if (isMaximized()) {
        showNormal();
    }
    resize(width, height);
    saveSettingsToDisk();
    showStatusToast(QString("Размер окна Melodia: %1 × %2").arg(width).arg(height));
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
            showStatusToast(QString("Плагины перезагружены (активно: %1)").arg(count));
        }, Qt::QueuedConnection);
    }).detach();
}

// ==================== ГЕНЕРАТОР ДИЗАЙН-СИСТЕМЫ MELODIA v3.1 (QSS) ====================

void MainWindow::applyVisualCustomization() {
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

    QFont appFont(m_settings.fontFamily, baseFontPt);
    qApp->setFont(appFont);

    if (m_visualizer) {
        m_visualizer->setAccentColor(ac);
    }

    QString melodiaQss = QString(
        "* { font-family: \"%1\", \"Segoe UI Variable\", \"Segoe UI\", sans-serif; font-size: %18px; color: %2; outline: none; }\n"
        "QWidget#topGlassPanel, QWidget#sideGlassPanel, QWidget#mainGlassPanel, "
        "QWidget#waveQuickPanel, QWidget#playerBottomDeck, QWidget#rightEdgeControlBar { "
        "  background-color: rgba(%3, %4, %5, %6); "
        "  border: 1px solid rgba(%7, %8, %9, %19); "
        "  border-radius: %10px; "
        "}\n"
        "QWidget#topTabAccentIndicator { "
        "  background-color: %11; "
        "  border-radius: 1.5px; "
        "}\n"
        "QSplitter#workspaceSplitter::handle { "
        "  background-color: transparent; "
        "}\n"
        "QSplitter#workspaceSplitter::handle:hover { "
        "  background-color: rgba(%13, %14, %15, 85); "
        "  border-radius: 3px; "
        "}\n"
        "QLabel#brandHeaderLabel { color: %11; font-size: 18px; font-weight: 800; padding: 0 6px; }\n"
        "QLabel#mainSectionTitle { color: %2; font-size: 18px; font-weight: 800; }\n"
        "QLabel#sectionSubHeader { color: rgba(%7, %8, %9, 155); font-size: 11px; font-weight: 700; letter-spacing: 0.6px; }\n"
        "QLabel#playbackStatusPill { "
        "  background-color: rgba(%13, %14, %15, 32); "
        "  border: 1px solid rgba(%13, %14, %15, 80); "
        "  border-radius: 8px; "
        "  padding: 2px 10px; "
        "  font-size: 11px; "
        "  font-weight: 700; "
        "  color: %11; "
        "}\n"
        "QPushButton { "
        "  background-color: rgba(%7, %8, %9, 20); "
        "  border: 1px solid rgba(%7, %8, %9, 28); "
        "  border-radius: %12px; "
        "  padding: 6px 14px; "
        "  color: %2; "
        "  font-weight: 600; "
        "}\n"
        "QPushButton:hover { "
        "  background-color: rgba(%13, %14, %15, 55); "
        "  border-color: %11; "
        "}\n"
        "QPushButton#wavePillBtn { "
        "  background-color: rgba(%7, %8, %9, 18); "
        "  border: 1px solid rgba(%7, %8, %9, 28); "
        "  border-radius: 9px; "
        "  padding: 4px 12px; "
        "  font-size: 12px; "
        "  font-weight: 600; "
        "}\n"
        "QPushButton#wavePillBtn:hover { "
        "  background-color: rgba(%13, %14, %15, 60); "
        "  border-color: %11; "
        "  color: %11; "
        "}\n"
        "QPushButton#iconOnlyBtn, QPushButton#modalCloseBtn { "
        "  background-color: transparent; "
        "  border: none; "
        "  border-radius: 8px; "
        "  padding: 2px; "
        "}\n"
        "QPushButton#iconOnlyBtn:hover, QPushButton#modalCloseBtn:hover { "
        "  background-color: rgba(%13, %14, %15, 48); "
        "  border: none; "
        "}\n"
        "QPushButton#serviceTabBtn:checked, QPushButton#mergeLibraryToggleBtn:checked { "
        "  background-color: rgba(%13, %14, %15, 44); "
        "  color: %11; "
        "  border: 1px solid %11; "
        "  border-radius: 10px; "
        "  font-weight: 700; "
        "}\n"
        "QPushButton#accentPrimaryBtn { "
        "  background-color: %11; "
        "  color: %16; "
        "  border: none; "
        "  border-radius: 10px; "
        "  padding: 6px 16px; "
        "  font-weight: 600; "
        "}\n"
        "QPushButton#accentPrimaryBtn:hover { background-color: %17; }\n"
        "QPushButton#circularPlayPauseBtn { "
        "  background-color: rgba(%13, %14, %15, 36); "
        "  border: 1.5px solid %11; "
        "  border-radius: 19px; "
        "  padding: 0px; "
        "}\n"
        "QPushButton#circularPlayPauseBtn:hover { "
        "  background-color: rgba(%13, %14, %15, 72); "
        "  border: 1.5px solid %17; "
        "}\n"
        "QToolButton#edgeBarBtn, QToolButton#edgeConsoleBtn, QToolButton#edgeGearBtn, "
        "QToolButton#edgeCloseBtn, QToolButton#trackActionBtn { "
        "  background-color: transparent; "
        "  border: none; "
        "  border-radius: 9px; "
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
        "  border-radius: 10px; "
        "  padding: 6px 12px; "
        "  color: %2; "
        "}\n"
        "QComboBox { "
        "  background-color: rgba(%7, %8, %9, 22); "
        "  border: 1px solid rgba(%7, %8, %9, 30); "
        "  border-radius: 10px; "
        "  padding: 6px 28px 6px 12px; "
        "  color: %2; "
        "}\n"
        "QComboBox::drop-down { "
        "  subcontrol-origin: padding; "
        "  subcontrol-position: top right; "
        "  width: 24px; "
        "  border-left: none; "
        "}\n"
        "QComboBox QAbstractItemView { "
        "  background-color: rgba(%3, %4, %5, 248); "
        "  border: 1px solid rgba(%7, %8, %9, 45); "
        "  border-radius: 10px; "
        "  padding: 4px; "
        "  color: %2; "
        "  selection-background-color: rgba(%13, %14, %15, 70); "
        "  selection-color: %11; "
        "  outline: none; "
        "}\n"
        "QLineEdit:focus, QComboBox:focus { border: 1.5px solid %11; }\n"
        "QListWidget { background: transparent; border: none; outline: none; }\n"
        "QListWidget#playlistSidebarWidget::item { "
        "  padding: 8px 8px; "
        "  border-radius: %12px; "
        "  color: rgba(%7, %8, %9, 205); "
        "}\n"
        "QListWidget#playlistSidebarWidget::item:hover { "
        "  background-color: rgba(%13, %14, %15, 40); "
        "  color: %2; "
        "}\n"
        "QListWidget#playlistSidebarWidget::item:selected { "
        "  background-color: rgba(%13, %14, %15, 48); "
        "  color: %11; "
        "  font-weight: 700; "
        "}\n"
        "QListWidget#mainTrackListWidget::item { padding: 2px 0px; border-radius: %12px; }\n"
        "QListWidget#mainTrackListWidget::item:selected { background: transparent; }\n"
        "QWidget#trackRowCard { background-color: transparent; border-radius: %12px; }\n"
        "QWidget#trackRowCard:hover { background-color: rgba(%7, %8, %9, 20); }\n"
        "QLabel#nowPlayingLabel { color: %2; font-size: 13px; font-weight: 800; }\n"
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
        "  background-color: rgba(%3, %4, %5, 248); "
        "  border: 1px solid rgba(%7, %8, %9, 38); "
        "  border-radius: 10px; "
        "  padding: 6px; "
        "}\n"
        "QMenu::item { padding: 7px 14px; border-radius: 7px; color: %2; }\n"
        "QMenu::item:selected { background-color: rgba(%13, %14, %15, 60); color: %11; font-weight: 700; }\n"
        "QWidget#settingsModalCard { "
        "  background-color: rgba(%3, %4, %5, 246); "
        "  border: 1px solid rgba(%7, %8, %9, %19); "
        "  border-radius: %10px; "
        "}\n"
        "QLabel#modalTitleLabel { color: %11; font-size: 17px; font-weight: 800; }\n"
        "QLabel#modalHintLabel { color: rgba(%7, %8, %9, 150); font-size: 12px; }\n"
        "QGroupBox { "
        "  background-color: rgba(%7, %8, %9, 14); "
        "  border: 1px solid rgba(%7, %8, %9, 26); "
        "  border-radius: %12px; "
        "  margin-top: 10px; "
        "  padding: 12px; "
        "  font-weight: 700; "
        "  color: %11; "
        "}\n"
        "QTabWidget::pane { "
        "  border: 1px solid rgba(%7, %8, %9, 25); "
        "  border-radius: %12px; "
        "  background-color: transparent; "
        "}\n"
        "QTabBar::scroller { width: 0px; }\n"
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
        "QScrollBar:vertical { width: 6px; background: transparent; }\n"
        "QScrollBar::handle:vertical { background: rgba(%13, %14, %15, 120); border-radius: 3px; min-height: 24px; }\n"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }\n"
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
    .arg(borderAlpha);

    setUpdatesEnabled(false);
    qApp->setStyleSheet(melodiaQss);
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
        QMetaObject::invokeMethod(this, [this, qstatus]() {
            showStatusToast(qstatus);
            onSelectServiceTab("Yandex");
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

void MainWindow::onSpotifyAuth(const QString& clientId, const QString& clientSecret) {
    saveSettingsToDisk();
    std::thread([this, clientId, clientSecret]() {
        QString qstatus;
        try {
            py::gil_scoped_acquire acquire;
            if (!m_pyServiceManager) return;
            std::string status = m_pyServiceManager.attr("connect_spotify")(
                clientId.toStdString(), clientSecret.toStdString()
            ).cast<std::string>();
            qstatus = QString::fromStdString(status);
        } catch (const std::exception& e) {
            qstatus = QString("Ошибка Spotify OAuth: %1").arg(e.what());
        }
        QMetaObject::invokeMethod(this, [this, qstatus]() {
            showStatusToast(qstatus);
            onSelectServiceTab("Spotify");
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
    if (m_isWindowFading) {
        if (afterFadeAction) afterFadeAction();
        return;
    }
    m_isWindowFading = true;

    if (m_windowFadeAnim) {
        m_windowFadeAnim->stop();
        m_windowFadeAnim->deleteLater();
        m_windowFadeAnim = nullptr;
    }

    m_windowFadeAnim = new QPropertyAnimation(this, "windowOpacity", this);
    m_windowFadeAnim->setDuration(150);
    m_windowFadeAnim->setStartValue(windowOpacity());
    m_windowFadeAnim->setEndValue(0.0);
    m_windowFadeAnim->setEasingCurve(QEasingCurve::OutCubic);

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
    setWindowOpacity(1.0);
    if (isMinimized()) {
        showNormal();
    } else if (!isVisible()) {
        show();
    }
    raise();
    activateWindow();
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
    if (m_windowFadeAnim) {
        m_windowFadeAnim->stop();
        m_windowFadeAnim->deleteLater();
        m_windowFadeAnim = nullptr;
    }
    m_isWindowFading = false;
    setWindowOpacity(1.0);
    QMainWindow::showEvent(event);
}

void MainWindow::changeEvent(QEvent* event) {
    if (event->type() == QEvent::WindowStateChange) {
        if (!isMinimized() && windowOpacity() < 0.99) {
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
    m_settings.windowWidth = width();
    m_settings.windowHeight = height();

    if (m_backdropDimmer && m_backdropDimmer->isVisible()) {
        m_backdropDimmer->setGeometry(rect());
    }
    if (m_toastLabel && m_toastLabel->isVisible()) {
        positionToastLabel();
    }
    if (m_debugConsolePanel && m_debugConsolePanel->isVisible()) {
        int x = width() - m_debugConsolePanel->width() - 66;
        int y = height() - m_debugConsolePanel->height() - 134;
        m_debugConsolePanel->move(qMax(16, x), qMax(64, y));
    }
    if (m_topTabIndicator && m_topTabIndicator->isVisible()) {
        QWidget* activeBtn = (m_activeService == "Spotify")
            ? static_cast<QWidget*>(m_tabSpotifyBtn)
            : (m_activeService == "Local" ? static_cast<QWidget*>(m_tabLocalBtn) : static_cast<QWidget*>(m_tabYandexBtn));
        if (m_isMergedLibrary) activeBtn = m_mergeLibraryBtn;
        animateTopTabIndicator(activeBtn);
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
    app["window_width"] = m_settings.windowWidth;
    app["window_height"] = m_settings.windowHeight;
    app["vignette_intensity"] = m_settings.vignetteIntensity;
    app["glow_intensity"] = m_settings.glowIntensity;
    app["border_opacity"] = m_settings.borderOpacity;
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
    srv["direct_stream_resolver"] = m_settings.directStreamResolver;
    root["services"] = srv;

    QJsonObject integ;
    integ["user_nickname"] = m_settings.userNickname;
    integ["user_status_text"] = m_settings.userStatusText;
    integ["user_avatar_path"] = m_settings.userAvatarPath;
    integ["discord_rpc_enabled"] = m_settings.discordRpcEnabled;
    integ["discord_client_id"] = m_settings.discordClientId;
    integ["auto_start_windows"] = m_settings.autoStartWindows;
    integ["close_to_tray"] = m_settings.closeToTray;
    integ["tray_notifications"] = m_settings.trayNotifications;
    root["integrations"] = integ;

    QDir().mkpath("config");
    QFile file("config/settings.json");
    if (file.open(QFile::WriteOnly)) {
        file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    }
}

void MainWindow::loadSettingsFromDisk() {
    QFile file("config/settings.json");
    if (!file.open(QFile::ReadOnly)) return;

    QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    QJsonObject app = root["appearance"].toObject();
    if (!app.isEmpty()) {
        m_settings.presetName = app["preset_name"].toString("Сакура");
        m_settings.themePath = app["theme"].toString(m_settings.themePath);
        m_settings.bgColor = QColor(app["bg_color"].toString("#1a1326"));
        m_settings.textColor = QColor(app["text_color"].toString("#f3eaff"));
        m_settings.accentColor = QColor(app["accent_color"].toString("#ff8fb1"));
        m_settings.panelOpacity = app["panel_opacity"].toInt(72);
        m_settings.panelRadius = app["panel_radius"].toInt(14);
        m_settings.fontFamily = app["font_family"].toString("Segoe UI");
        m_settings.wallpaperPath = app["wallpaper_path"].toString("");
        m_settings.windowOpacity = app["window_opacity"].toInt(96);
        m_settings.transparentWindowBg = app["transparent_window_bg"].toBool(false);
        m_settings.windowWidth = app["window_width"].toInt(1372);
        m_settings.windowHeight = app["window_height"].toInt(757);
        m_settings.vignetteIntensity = app["vignette_intensity"].toInt(35);
        m_settings.glowIntensity = app["glow_intensity"].toInt(65);
        m_settings.borderOpacity = app["border_opacity"].toInt(28);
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
    }

    QJsonObject integ = root["integrations"].toObject();
    if (!integ.isEmpty()) {
        m_settings.userNickname = integ["user_nickname"].toString(m_settings.userNickname);
        m_settings.userStatusText = integ["user_status_text"].toString(m_settings.userStatusText);
        m_settings.userAvatarPath = integ["user_avatar_path"].toString("");
        m_settings.discordRpcEnabled = integ["discord_rpc_enabled"].toBool(true);
        m_settings.discordClientId = integ["discord_client_id"].toString(m_settings.discordClientId);
        m_settings.autoStartWindows = integ["auto_start_windows"].toBool(SettingsDialog::isWindowsAutoStartEnabled());
        m_settings.closeToTray = integ["close_to_tray"].toBool(true);
        m_settings.trayNotifications = integ["tray_notifications"].toBool(true);
    }
}
