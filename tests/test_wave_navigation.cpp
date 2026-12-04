#include "MainWindow.h"
#include "ModalPanel.h"
#include "MelodiaComboBox.h"
#include "CoverImage.h"
#include <QComboBox>
#include "HomePage.h"
#include "Onboarding.h"
#include "AppTranslator.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QLabel>
#include <QFile>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>
#include <QVBoxLayout>
#include <tuple>
#include <QScrollBar>
#include <QStackedWidget>
#include <QWheelEvent>
#include <QMenu>
#include <QPixmapCache>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTest>
#include <QVariantAnimation>

class WaveNavigationTest : public QObject {
    Q_OBJECT

private slots:
    void openingCurrentWaveKeepsThePlayingQueue() {
        MainWindow window;
        window.show();
        auto* button = window.findChild<QPushButton*>("showCurrentWave");
        auto* generate = window.findChild<QPushButton*>("startNewWave");
        QVERIFY(button && generate && generate->menu());
        QCOMPARE(generate->menu()->actions().size(), 3);

        py::gil_scoped_release release;
        button->click();
        QVERIFY(window.m_showingWave);
        QCOMPARE(window.m_trackListWidget->count(), 0);
        QVERIFY(window.m_catalogMessage->isVisible());
        QCOMPARE(window.m_playRequestId.load(), 0u);

        TrackItemData current;
        current.trackId = "current";
        current.title = "Current recording";
        current.service = "Spotify";
        TrackItemData next = current;
        next.trackId = "next";
        next.title = "Next recording";
        window.m_waveTracks = {current, next};
        window.m_playQueue = window.m_waveTracks;
        window.m_playQueueIndex = 0;
        window.m_currentTrack = current;
        window.m_hasCurrentTrack = true;
        window.m_playingWave = true;
        window.m_playRequestId.store(42);

        for (int i = 0; i < 3; ++i) {
            window.onOpenPlaylistsTab();
            auto* home = window.findChild<QPushButton*>("brandHeaderLabel");
            QVERIFY(home);
            home->click();
            QCOMPARE(window.m_centerStack->currentWidget(), window.m_homePage);
            QCOMPARE(window.m_playRequestId.load(), 42u);
            button->click();
            QCOMPARE(window.m_playRequestId.load(), 42u);
            QCOMPARE(window.m_playQueueIndex, 0);
            QVERIFY(window.m_playingWave);
            QCOMPARE(window.m_trackListWidget->currentRow(), 0);
            QCOMPARE(window.m_trackListWidget->count(), 2);
            QCOMPARE(window.m_displayedTracks.at(1).trackId, next.trackId);
        }

        const auto waveRequests = [&] {
            py::gil_scoped_acquire acquire;
            return window.m_pyServiceManager.attr("wave_requests").cast<int>();
        };
        QCOMPARE(waveRequests(), 0);
        QVERIFY(!window.m_loadingWave);
        generate->menu()->actions().at(0)->trigger();
        QTRY_VERIFY(!window.m_loadingWave);
        QCOMPARE(waveRequests(), 1);
        QCOMPARE(window.m_playQueue.at(1).trackId, next.trackId);
    }

    void waveAppendsInPlaceAndKeepsCurrentRow() {
        MainWindow window;
        window.show();
        TrackItemData current;
        current.trackId = "current";
        current.title = "Current recording";
        current.service = "Spotify";
        window.m_waveTracks = {current};
        window.m_playQueue = window.m_waveTracks;
        window.m_playQueueIndex = 0;
        window.m_currentTrack = current;
        window.m_hasCurrentTrack = true;
        window.m_playingWave = true;
        window.onShowWave();
        auto* const first = window.m_trackListWidget->item(0);
        py::gil_scoped_release release;
        window.requestWave("Spotify", false);
        window.requestWave("Spotify", false);
        QTRY_VERIFY(!window.m_loadingWave);
        QCOMPARE(window.m_playQueue.size(), 2);
        QCOMPARE(window.m_playQueue.last().trackId, QString("replacement"));
        QCOMPARE(window.m_trackListWidget->item(0), first);
        QCOMPARE(window.m_trackListWidget->currentRow(), 0);
        QCOMPARE(window.m_playQueueIndex, 0);
        QCOMPARE(window.m_playRequestId.load(), 0u);
        py::gil_scoped_acquire acquire;
        QCOMPARE(window.m_pyServiceManager.attr("wave_requests").cast<int>(), 1);
    }

    void artistRowsIgnoreLateResultsAndPlaybackSelection() {
        MainWindow window;
        window.show();
        py::gil_scoped_release release;
        const auto artist = [](const QString& id) {
            return QVariantMap{{"id", id}, {"source", "Yandex"}, {"kind", "artist"}, {"title", id}};
        };
        window.openCatalogEntity(artist("slow"));
        window.openCatalogEntity(artist("first"));
        window.openCatalogEntity(artist("first"));
        QTRY_COMPARE(window.m_trackListWidget->count(), 6);
        QCOMPARE(window.m_displayedTracks.size(), 48);
        QCOMPARE(window.m_displayedTracks.first().trackId, QString("first-0"));
        auto* const initialRow = window.m_trackListWidget->item(0);
        QTest::qWait(320);
        QCOMPARE(window.m_trackListWidget->item(0), initialRow);
        QCOMPARE(window.m_displayedTracks.first().trackId, QString("first-0"));

        window.m_artistTrackToggle->click();
        QTRY_COMPARE(window.m_trackListWidget->count(), 48);
        auto* const scroll = window.m_trackListWidget->verticalScrollBar();
        QTRY_VERIFY(scroll->maximum() > 200);
        scroll->setValue(193);
        window.m_currentTrack = window.m_displayedTracks.last();
        window.m_hasCurrentTrack = true;
        window.updateActiveTrackVisuals();
        QCOMPARE(scroll->value(), 193);
        QCOMPARE(window.m_trackListWidget->item(0), initialRow);

        window.m_artistTrackToggle->click();
        QCOMPARE(window.m_trackListWidget->count(), 48);
        for (int i = 0; i < 48; ++i) {
            QCOMPARE(window.m_trackListWidget->item(i)->isHidden(), i >= 6);
            QCOMPARE(window.m_displayedTracks.at(i).trackId, "first-" + QString::number(i));
        }
    }

    void wheelEasesAndPageFadeHonorsReducedMotion() {
        MainWindow window;
        window.show();
        QList<TrackItemData> tracks;
        for (int i = 0; i < 1600; ++i) {
            TrackItemData track;
            track.trackId = QString::number(i);
            track.title = "Local track " + track.trackId;
            track.service = "Local";
            tracks.append(track);
        }
        py::gil_scoped_release release;
        QTest::qWait(150);
        window.populateTrackList(tracks, "Large library");
        auto* viewport = window.m_trackListWidget->viewport();
        auto* scroll = window.m_trackListWidget->verticalScrollBar();
        QTRY_VERIFY(scroll->maximum() > 1000);
        QWheelEvent wheel(QPointF(50, 50), viewport->mapToGlobal(QPoint(50, 50)), {},
                          QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(viewport, &wheel);
        QCOMPARE(scroll->value(), 0);
        QTRY_VERIFY(scroll->value() > 0);
        QVERIFY(wheel.isAccepted());

        window.onShowHome();
        auto* overlay = window.m_centerStack->findChild<QWidget*>("pageTransition");
        QVERIFY(overlay && overlay->isVisible());
        QTRY_VERIFY(!window.m_centerStack->findChild<QWidget*>("pageTransition"));

        QSettings prefs("Melodia", "Melodia");
        prefs.setValue("interface/reduceMotion", true);
        window.applyVisualCustomization();
        window.onOpenPlaylistsTab();
        QVERIFY(!window.m_centerStack->findChild<QWidget*>("pageTransition"));
        prefs.remove("interface/reduceMotion");
    }

    void rapidMotionUsesLatestSelection() {
        MainWindow window;
        window.show();
        py::gil_scoped_release release;
        QTest::qWait(170);
        auto* highlight = window.findChild<QWidget*>("navigationHighlight");
        QVERIFY(highlight);
        window.m_tabYandexBtn->click();
        QTRY_COMPARE(highlight->geometry(), window.m_tabYandexBtn->geometry());
        QVERIFY(highlight->isVisible());
        const auto outputPath = qEnvironmentVariable("MELODIA_QA_SCREENSHOTS");
        if (!outputPath.isEmpty())
            QVERIFY(window.m_headerNavigation->grab().save(QDir(outputPath).filePath("navigation-start.png")));
        window.m_tabSpotifyBtn->click();
        QVERIFY(highlight->findChild<QVariantAnimation*>("navigation"));
        if (!outputPath.isEmpty()) {
            QTest::qWait(55);
            QVERIFY(window.m_headerNavigation->grab().save(QDir(outputPath).filePath("navigation-moving.png")));
        }
        window.m_tabLocalBtn->click();
        window.m_tabPlaylistsBtn->click();
        QTRY_COMPARE(highlight->geometry(), window.m_tabPlaylistsBtn->geometry());
        QTRY_VERIFY(!highlight->findChild<QVariantAnimation*>("navigation"));
        if (!outputPath.isEmpty())
            QVERIFY(window.m_headerNavigation->grab().save(QDir(outputPath).filePath("navigation-final.png")));

        window.onOpenSettingsModal(0);
        auto* toggle = window.m_settingsView->findChild<QToolButton*>("advancedAppearanceToggle");
        auto* advanced = window.m_settingsView->findChild<QWidget*>("advancedAppearance");
        QVERIFY(toggle && advanced);
        toggle->click();
        QTest::qWait(45);
        toggle->click();
        toggle->click();
        QTRY_VERIFY(advanced->isVisible() && advanced->maximumHeight() == QWIDGETSIZE_MAX);
        window.onToggleDebugConsole();
        window.onToggleDebugConsole();
        window.onToggleDebugConsole();
        QTRY_VERIFY(window.m_debugConsolePanel->isVisible());

        QSettings prefs("Melodia", "Melodia");
        prefs.setValue("interface/reduceMotion", true);
        window.applyVisualCustomization();
        toggle->click();
        QVERIFY(!advanced->isVisible());
        window.onToggleDebugConsole();
        QVERIFY(!window.m_debugConsolePanel->isVisible());
        window.onShowHome();
        QVERIFY(!window.m_centerStack->findChild<QWidget*>("pageTransition"));
        prefs.remove("interface/reduceMotion");
    }

    void measureLibraryScroll() {
        if (!qEnvironmentVariableIsSet("MELODIA_MEASURE_SCROLL")) QSKIP("Optional native render measurement");

        class PaintTimes : public QObject {
        public:
            QElapsedTimer clock;
            QList<qint64> intervals;
            qint64 previous = -1;
        protected:
            bool eventFilter(QObject*, QEvent* event) override {
                if (event->type() == QEvent::Paint) {
                    const auto now = clock.nsecsElapsed();
                    if (previous >= 0) intervals.append(now - previous);
                    previous = now;
                }
                return false;
            }
        };

        MainWindow window;
        window.resize(1280, 720);
        window.show();
        QList<TrackItemData> tracks;
        for (int i = 0; i < 1600; ++i) {
            TrackItemData track;
            track.trackId = QString::number(i);
            track.title = "Local track " + track.trackId;
            track.service = "Local";
            tracks.append(track);
        }
        py::gil_scoped_release release;
        QTest::qWait(250);
        window.populateTrackList(tracks, "Large library");
        window.appendNextTrackPage(1600);
        QCOMPARE(window.m_trackListWidget->count(), 1600);
        auto* viewport = window.m_trackListWidget->viewport();
        const auto measure = [&] {
            auto* slider = window.m_trackListWidget->verticalScrollBar();
            slider->setValue(0);
            QTest::qWait(180);
            PaintTimes paints;
            paints.clock.start();
            viewport->installEventFilter(&paints);
            QTimer wheelTimer;
            wheelTimer.setTimerType(Qt::PreciseTimer);
            QObject::connect(&wheelTimer, &QTimer::timeout, viewport, [viewport] {
                QWheelEvent wheel(QPointF(90, 90), viewport->mapToGlobal(QPoint(90, 90)), {},
                                  QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
                QApplication::sendEvent(viewport, &wheel);
            });
            QEventLoop loop;
            QTimer::singleShot(2400, &loop, &QEventLoop::quit);
            wheelTimer.start(83);
            loop.exec();
            viewport->removeEventFilter(&paints);
            auto& intervals = paints.intervals;
            QVERIFY(intervals.size() >= 20);
            std::sort(intervals.begin(), intervals.end());
            qInfo("Scroll at %dx%d: %lld viewport paint intervals, median %.2f ms, p95 %.2f ms, max %.2f ms; offset %d",
                  window.width(), window.height(), static_cast<long long>(intervals.size()),
                  intervals.at(intervals.size() / 2) / 1e6, intervals.at(intervals.size() * 95 / 100) / 1e6,
                  intervals.last() / 1e6, slider->value());
        };
        measure();
        window.resize(2560, 1080);
        QTest::qWait(450);
        QCOMPARE(window.size(), QSize(2560, 1080));
        measure();
    }

    void settingsPolishKeepsNativeWindowAndPreferences() {
        MainWindow window;
        window.show();
        py::gil_scoped_release release;
        QTest::qWait(320);
        QCOMPARE(window.m_settings.startupTab, QString("Home"));
        QCOMPARE(window.m_centerStack->currentWidget(), window.m_homePage);
        auto* options = window.findChild<QToolButton*>("playbackActions");
        QVERIFY(options && options->menu());
        QCOMPARE(options->menu()->actions().size(), 4);
        QVERIFY(window.findChild<QPushButton*>("profileHeaderButton")->icon().isNull() == false);
        window.onOpenSettingsModal(5);

        MelodiaComboBox* startup = nullptr;
        QComboBox* language = nullptr;
        for (auto* combo : window.m_settingsView->findChildren<QComboBox*>()) {
            if (combo->findData("Home") != -1) startup = dynamic_cast<MelodiaComboBox*>(combo);
            if (combo->findData("system") != -1) language = combo;
        }
        QVERIFY(startup && language);
        QCOMPARE(startup->currentData().toString(), QString("Home"));
        startup->setCurrentIndex(startup->findData("Spotify"));
        window.saveSettingsToDisk();
        window.loadSettingsFromDisk();
        QCOMPARE(window.m_settings.startupTab, QString("Spotify"));
        startup->setCurrentIndex(startup->findData("Home"));
        window.saveSettingsToDisk();

        QTest::mouseClick(language, Qt::LeftButton);
        QTRY_VERIFY(language->view()->isVisible());
        QCOMPARE(language->view()->window()->objectName(), QString("melodiaComboPopup"));
        QTest::keyClick(language->view(), Qt::Key_Escape);
        QTRY_VERIFY(!language->view()->isVisible());

        const QDir output(qEnvironmentVariable("MELODIA_QA_SCREENSHOTS"));
        const bool capture = qEnvironmentVariableIsSet("MELODIA_QA_SCREENSHOTS");
        if (capture) {
            for (const auto& theme : {
                     std::tuple{"dark", QColor("#050505"), QColor("#ffffff"), 92},
                     std::tuple{"light", QColor("#f0eee7"), QColor("#ada785"), 100},
                     std::tuple{"custom", QColor("#102a38"), QColor("#e297b1"), 70}}) {
                const auto& [name, background, accent, opacity] = theme;
                window.m_settings.bgColor = background;
                window.m_settings.accentColor = accent;
                window.m_settings.dropdownOpacity = opacity;
                window.applyVisualCustomization();
                language->showPopup();
                QTRY_VERIFY(language->view()->isVisible());
                QTest::qWait(170);
                auto* popup = language->view()->window();
                QVERIFY(popup->grab().save(output.filePath(QString("dropdown-%1.png").arg(name))));
                language->hidePopup();
                QTRY_VERIFY(!language->view()->isVisible());
            }
        }

        window.onOpenSettingsModal(0);
        auto* advancedToggle = window.m_settingsView->findChild<QToolButton*>("advancedAppearanceToggle");
        auto* advanced = window.m_settingsView->findChild<QWidget*>("advancedAppearance");
        QVERIFY(advancedToggle && advanced && !advanced->isVisible());
        QTest::mouseClick(advancedToggle, Qt::LeftButton);
        QVERIFY(advanced->isVisible());
        QTest::mouseClick(advancedToggle, Qt::LeftButton);
        QTRY_VERIFY(!advanced->isVisible());

        window.onOpenSettingsModal(1);
        auto* presets = window.findChild<QComboBox*>("eqPresetCombo");
        QVERIFY(presets && presets->isVisible());
        const int rock = presets->findData("Rock");
        QVERIFY(rock > 0);
        presets->setCurrentIndex(rock);
        QVERIFY(QMetaObject::invokeMethod(presets, "activated", Q_ARG(int, rock)));
        QCOMPARE(window.m_settings.eqPresetName, QString("Rock"));
        QCOMPARE(window.m_settings.eqBandsDb.at(0), 5);

        window.onOpenSettingsModal(2);
        QTest::qWait(200);
        if (capture) {
            window.resize(960, 620);
            QTest::qWait(240);
            QVERIFY(window.m_topGlassBar->rect().contains(window.m_topNicknameBtn->geometry()));
            for (auto* button : window.m_headerNavigation->findChildren<QPushButton*>()) {
                QVERIFY2(button->width() >= button->fontMetrics().horizontalAdvance(button->text()),
                         qPrintable(button->text()));
            }
            QVERIFY(window.grab().save(output.filePath("sources-compact.png")));
            window.showMaximized();
            QTRY_VERIFY(window.isMaximized());
            QTest::qWait(240);
            QVERIFY(window.grab().save(output.filePath("sources-maximized.png")));
            window.showNormal();
            window.resize(1372, 757);
            QTest::qWait(240);
        }
        if (capture) {
            QVERIFY(window.grab().save(output.filePath("sources.png")));
            QPushButton* connectButton = nullptr;
            for (auto* button : window.m_settingsView->findChildren<QPushButton*>("accentPrimaryBtn")) {
                if (button->isVisible() && button->parentWidget()->window() == &window) {
                    if (button->text() == "Подключить" || button->text() == "Connect") {
                        connectButton = button;
                        break;
                    }
                }
            }
            QVERIFY(connectButton);
            bool captured = false;
            QTimer::singleShot(210, &window, [&] {
                auto* dialog = window.findChild<QDialog*>("inlineModalBody");
                if (!dialog) return;
                captured = window.grab().save(output.filePath("embedded-modal.png"));
                dialog->reject();
            });
            QTest::mouseClick(connectButton, Qt::LeftButton);
            QVERIFY(captured);
        }

        bool embedded = false;
        ModalPanel panel(&window);
        auto* layout = new QVBoxLayout(&panel);
        auto* input = new QLineEdit(&panel);
        input->setEchoMode(QLineEdit::Password);
        layout->addWidget(input);
        panel.setWindowTitle("Test credentials");
        QTimer::singleShot(210, &panel, [&] {
            auto* overlay = window.findChild<QWidget*>("inlineModalOverlay");
            embedded = !panel.isWindow() && panel.window() == &window && overlay && overlay->isVisible();
            QTest::keyClicks(input, "fake-local");
            panel.accept();
        });
        QCOMPARE(panel.exec(), int(QDialog::Accepted));
        QVERIFY(embedded);
        QCOMPARE(input->text(), QString("fake-local"));
        QVERIFY(!panel.isVisible());
    }

    void playerKeepsCoverForTheSameRecording() {
        MainWindow window;
        TrackItemData track;
        track.service = "Spotify";
        track.trackId = "0123456789012345678901";
        track.spotifyUri = "spotify:track:" + track.trackId;
        window.updateNowPlayingCover(track);
        QPixmap cover(32, 32);
        cover.fill(Qt::cyan);
        window.m_nowPlayingCover->setPixmap(cover);
        track.url = "https://open.spotify.com/track/" + track.trackId;
        window.updateNowPlayingCover(track);
        QCOMPARE(window.m_nowPlayingCover->pixmap().cacheKey(), cover.cacheKey());
        track.trackId = "1111111111111111111111";
        window.updateNowPlayingCover(track);
        QVERIFY(window.m_nowPlayingCover->pixmap().isNull());
        QCOMPARE(CoverImage::remoteUrl("spotify:image:0123456789abcdef0123456789abcdef01234567").host(),
                 QString("i.scdn.co"));
        QVERIFY(CoverImage::remoteUrl("https://x@i.scdn.co/image/item").isEmpty());
    }

    void capturePolishedWorkspace() {
        const auto outputPath = qEnvironmentVariable("MELODIA_QA_SCREENSHOTS");
        if (outputPath.isEmpty()) QSKIP("Optional native screenshot capture");
        const QDir output(outputPath);
        const auto artPath = qEnvironmentVariable("MELODIA_QA_ART");
        const QDir art(artPath);
        const auto covers = artPath.isEmpty() ? QStringList{} : art.entryList({"*.jpg", "*.png"}, QDir::Files);
        QPixmapCache::setCacheLimit(32768);
        QVERIFY(QDir().mkpath("plugins"));
        QFile plugin("plugins/listening_log.py");
        QVERIFY(plugin.open(QIODevice::WriteOnly));
        QVERIFY(plugin.write("# Fixture for the plugin list\n") > 0);
        plugin.close();


        MainWindow window;
        QList<TrackItemData> tracks;
        const QStringList titles{"Second Light", "The Balcony", "Night Walk", "Blue April", "Before Dawn", "Field Notes"};
        for (int i = 0; i < 12; ++i) {
            TrackItemData track;
            track.trackId = QString::number(i).rightJustified(22, '0');
            track.title = titles.at(i % titles.size());
            track.artist = i % 2 == 0 ? "Juniper" : "Tape + Glass";
            track.service = i % 2 == 0 ? "Spotify" : "Yandex";
            if (track.service == "Yandex") track.trackId.prepend("ym_");
            track.spotifyUri = track.service == "Spotify" ? "spotify:track:" + track.trackId : QString{};
            track.url = track.spotifyUri.isEmpty() ? "ym_track://" + track.trackId : track.spotifyUri;
            track.albumId = track.trackId;
            track.albumName = i % 2 == 0 ? "Low Sun" : "Outside the Frame";
            track.durationMs = (169 + i * 19) * 1000;
            if (!covers.isEmpty()) {
                track.coverPath = art.filePath(covers.at(i % covers.size()));
                track.coverUrl = QString("https://i.scdn.co/image/demo%1").arg(i);
                QPixmap pixmap(track.coverPath);
                if (!pixmap.isNull()) {
                    for (int side : {38, 118}) {
                        QPixmapCache::insert(track.coverUrl + "#home-" + QString::number(side),
                            pixmap.scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
                    }
                }
            }
            window.m_homePage->recordPlayback(track);
            track.coverUrl.clear();
            tracks.append(track);
        }

        py::gil_scoped_release release;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(320);
        auto* home = window.findChild<QPushButton*>("brandHeaderLabel");
        QVERIFY(home);
        const QList<QSize> sizes{{960,620}, {1280,720}, {1372,757}, {1440,900},
                                 {1600,900}, {1920,1080}, {2560,1080}};
        for (const auto& size : sizes) {
            const QString suffix = QString("%1x%2").arg(size.width()).arg(size.height());
            window.resize(size);
            home->click();
            QTest::qWait(240);
            QCOMPARE(window.size(), size);
            QVERIFY(window.grab().save(output.filePath("home-" + suffix + ".png")));
            window.onOpenSettingsModal(1);
            QTest::qWait(240);
            auto* presets = window.findChild<QComboBox*>("eqPresetCombo");
            QVERIFY(presets && presets->isVisible());
            QVERIFY(presets->parentWidget()->width() >= presets->width());
            QVERIFY(window.grab().save(output.filePath("equalizer-" + suffix + ".png")));
            window.populateTrackList(tracks, window.tr("Медиатека"));
            QTest::qWait(240);
            QVERIFY(window.m_trackListWidget->isVisible());
            QVERIFY(window.grab().save(output.filePath("library-" + suffix + ".png")));
        }
        window.resize(1440, 900);
        for (const auto& [index, name] : {std::pair{0, "appearance"}, {2, "providers"}, {3, "profile"}, {4, "plugins"}, {5, "general"}}) {
            window.onOpenSettingsModal(index);
            QTest::qWait(240);
            QVERIFY(window.grab().save(output.filePath(QString::fromLatin1(name) + ".png")));
        }
    }

    void captureVisualContract() {
        const auto outputPath = qEnvironmentVariable("MELODIA_QA_SCREENSHOTS");
        if (outputPath.isEmpty()) QSKIP("Optional native screenshot capture");
        const QDir output(outputPath);
        QSettings prefs("Melodia", "Melodia");
        prefs.remove("onboarding/stage");
        MainWindow window;
        window.m_settings.userNickname = "Слушатель";
        window.updateTopProfileBadge();
        for (int i = 0; i < 6; ++i) {
            TrackItemData track;
            track.trackId = QString::number(i).rightJustified(22, '0');
            track.title = QString("Demo track %1").arg(i + 1);
            track.artist = "Melodia";
            track.service = "Spotify";
            track.spotifyUri = "spotify:track:" + track.trackId;
            track.albumId = QString::number(i / 2 + 1).rightJustified(22, '0');
            track.albumName = QString("Demo album %1").arg(i / 2 + 1);
            window.m_homePage->recordPlayback(track);
        }
        py::gil_scoped_release release;
        Onboarding onboarding("Слушатель", {}, nullptr);
        onboarding.show();
        QVERIFY(QTest::qWaitForWindowExposed(&onboarding));
        QTest::qWait(550);
        for (auto* language : onboarding.findChildren<QPushButton*>("onboardingLanguage")) {
            if (language->text() == "Русский") QTest::mouseClick(language, Qt::LeftButton);
        }
        QCOMPARE(AppTranslator::preference(), QString("ru"));
        QVERIFY(onboarding.grab().save(output.filePath("onboarding-1.png")));
        auto* next = onboarding.findChild<QPushButton*>("accentPrimaryBtn");
        QVERIFY(next && next->isVisible());
        QTest::mouseClick(next, Qt::LeftButton);
        QCOMPARE(prefs.value("onboarding/stage").toInt(), 1);
        auto initialFrame = onboarding.grab().toImage();
        QVERIFY(initialFrame.save(output.filePath("profile-frame-0.png")));
        int changed = 0;
        for (int i = 1; i < 6; ++i) {
            QTest::qWait(34);
            auto frame = onboarding.grab().toImage();
            changed += frame != initialFrame;
            QVERIFY(frame.save(output.filePath("profile-frame-%1.png").arg(i)));
            initialFrame = frame;
        }
        QVERIFY(changed >= 3);
        QTest::qWait(160);
        QVERIFY(onboarding.grab().save(output.filePath("onboarding-2.png")));
        QTest::mouseClick(next, Qt::LeftButton);
        QTest::qWait(380);
        QCOMPARE(prefs.value("onboarding/stage").toInt(), 2);
        QVERIFY(!next->isEnabled());
        QVERIFY(onboarding.grab().save(output.filePath("onboarding-3.png")));
        onboarding.close();
        prefs.remove("onboarding/stage");

        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(350);
        auto* home = window.findChild<QPushButton*>("brandHeaderLabel");
        QVERIFY(home);
        QTest::mouseClick(home, Qt::LeftButton);
        QCOMPARE(window.m_centerStack->currentWidget(), window.m_homePage);
        const QList<QSize> sizes{{1280,720}, {1372,757}, {1440,900}, {1600,900}, {2560,1080}};
        for (const auto& size : sizes) {
            window.resize(size);
            QTest::qWait(90);
            QVERIFY(window.m_homePage->isVisible());
            qInfo("Requested Home size %dx%d, actual %dx%d", size.width(), size.height(), window.width(), window.height());
        }
        window.showMaximized();
        QTest::qWait(300);
        QVERIFY(window.isMaximized());
        window.showFullScreen();
        QTest::qWait(300);
        QVERIFY(window.isFullScreen());
        window.showNormal();
        QTest::qWait(260);
        window.resize(1440, 900);
        QTest::qWait(260);
        QVERIFY(window.grab().save(output.filePath("home.png")));
        window.m_settings.bgColor = QColor("#eee7da");
        window.m_settings.accentColor = QColor("#caad90");
        window.m_settings.textColor = Qt::white;
        window.applyVisualCustomization();
        QTest::qWait(250);
        const auto icon = window.m_btnPlayPause->icon().pixmap(18, 18).toImage();
        bool darkPixel = false;
        for (int y = 0; y < icon.height() && !darkPixel; ++y) {
            for (int x = 0; x < icon.width(); ++x) {
                const auto color = icon.pixelColor(x, y);
                if (color.alpha() > 200 && color.lightness() < 70) darkPixel = true;
            }
        }
        QVERIFY(darkPixel);
        QVERIFY(window.grab().save(output.filePath("home-light.png")));
    }

    void onboardingResumesAndRequiresBothServices() {
        QSettings settings("Melodia", "Melodia");
        settings.remove("onboarding/stage");
        {
            Onboarding first("Listener", {}, nullptr);
            const auto buttons = first.findChildren<QPushButton*>();
            auto next = std::find_if(buttons.begin(), buttons.end(), [](const QPushButton* button) {
                return button->accessibleName() == "onboardingNext";
            });
            QVERIFY(next != buttons.end());
            (*next)->click();
            QCOMPARE(settings.value("onboarding/stage").toInt(), 1);
            (*next)->click();
            QCOMPARE(settings.value("onboarding/stage").toInt(), 2);
            QVERIFY(!(*next)->isEnabled());
        }
        Onboarding resumed("Listener", {}, nullptr);
        auto* next = resumed.findChild<QPushButton*>("accentPrimaryBtn");
        QVERIFY(next && !next->isEnabled());
        resumed.spotifyStatus({}, false, true);
        QVERIFY(!next->isEnabled());
        resumed.yandexStatus(true);
        QVERIFY(next->isEnabled());
        next->click();
        QCOMPARE(resumed.result(), int(QDialog::Accepted));
        QVERIFY(!settings.contains("onboarding/stage"));
    }

    void homeRestoresRecentTracksAndAlbumLinks() {
        TrackItemData track;
        track.trackId = "0123456789012345678901";
        track.title = "Recorded after playback";
        track.service = "Spotify";
        track.spotifyUri = "spotify:track:" + track.trackId;
        track.albumId = "1234567890123456789012";
        track.albumName = "Album";
        {
            HomePage home(nullptr);
            home.recordPlayback(track);
        }

        QVERIFY(QDir().mkpath("config/home"));
        QImage tileImage(300, 180, QImage::Format_RGB32);
        tileImage.fill(QColor(255, 0, 0));
        QVERIFY(tileImage.save("config/home/spotify.png"));

        HomePage restored(nullptr);
        QSignalSpy albums(&restored, &HomePage::openAlbum);
        bool played = false;
        connect(&restored, &HomePage::playRecent, this, [&](const QList<TrackItemData>& recent, int index) {
            played = index == 0 && recent.size() == 1 && recent.at(index).spotifyUri == track.spotifyUri;
        });
        restored.resize(760, 580);
        restored.show();
        auto* spotifyTile = restored.findChild<QPushButton*>("homeSpotify");
        auto* yandexTile = restored.findChild<QPushButton*>("homeYandex");
        QVERIFY(spotifyTile && yandexTile);
        QCOMPARE(spotifyTile->text(), QString("Spotify"));
        QVERIFY(!yandexTile->text().isEmpty());
        const auto spot = spotifyTile->grab().toImage();
        const auto yndx = yandexTile->grab().toImage();
        const auto spotPixel = spot.pixelColor(spot.width() - 24, spot.height() / 2);
        const auto yndxPixel = yndx.pixelColor(yndx.width() - 24, yndx.height() / 2);
        QVERIFY(spotPixel.red() > spotPixel.green() + 70);
        QVERIFY(qAbs(yndxPixel.red() - yndxPixel.green()) < 25);
        auto* album = restored.findChild<QToolButton*>("homeHistoryCard");
        auto* recent = restored.findChild<QToolButton*>("homeHistoryTrack");
        QVERIFY(album && recent);
        album->click();
        QCOMPARE(albums.size(), 1);
        QCOMPARE(albums.first().first().toMap().value("id").toString(), track.albumId);
        recent->click();
        QVERIFY(played);
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QTemporaryDir profile;
    const QDir runtime(QCoreApplication::applicationDirPath());
    if (!profile.isValid() || !QDir::setCurrent(profile.path())) return 1;
    QDirIterator assets(runtime.filePath("assets"), QDir::Files, QDirIterator::Subdirectories);
    while (assets.hasNext()) {
        const auto source = assets.next();
        const auto path = runtime.relativeFilePath(source);
        if (path.startsWith("assets/covers/")) continue;
        if (!QDir().mkpath(QFileInfo(path).path()) || !QFile::copy(source, path)) return 1;
    }
    qputenv("MELODIA_SOLOIST_DATA_DIR", profile.path().toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile.path());
    if (qEnvironmentVariableIsSet("MELODIA_QA_LANGUAGE")) {
        AppTranslator::setPreference(qEnvironmentVariable("MELODIA_QA_LANGUAGE"));
    }
    AppTranslator translator;
    app.installTranslator(&translator);
    QDir().mkpath("config");
    QFile seed("config/settings.json");
    if (!seed.open(QIODevice::WriteOnly) || seed.write(R"({"appearance":{"preset_name":"Монохром"}})") < 0) return 1;
    seed.close();
    QSettings("Melodia", "Melodia").setValue("onboarding/complete", true);
    py::scoped_interpreter python{};
    py::exec(R"(
import sys
import time
import types

class ServiceManager:
    wave_requests = 0

    def get_my_wave_recommendations(self, source, restart):
        self.wave_requests += 1
        if source == 'Spotify' and not restart:
            return [dict(track_id=id, title=id, artist='Artist', service='Spotify')
                    for id in ('current', 'replacement', 'replacement')]
        return []

    def open_catalog_entity(self, entity):
        if entity["id"] == "slow":
            time.sleep(0.25)
        tracks = [dict(track_id=f'{entity["id"]}-{i}', title=f'Track {i}', artist=entity["title"],
                       service=entity["source"]) for i in range(48)]
        return dict(entity=entity, tracks=tracks + tracks[:1], albums=[], message="")

    def __getattr__(self, _name):
        return lambda *_args: []

sys.modules['music_services'] = types.SimpleNamespace(ServiceManager=ServiceManager)
)");
    WaveNavigationTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_wave_navigation.moc"
