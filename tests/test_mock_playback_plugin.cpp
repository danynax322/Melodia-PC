// The contract must run in Release too. Some checks invoke the API under test.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include <QCoreApplication>
#include <QTimer>
#include <cassert>
#include <iostream>
#include "PlaybackManager.h"
#include "MockPlaybackPlugin.h"

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    PlaybackManager mgr;
    auto* mock = new MockPlaybackPlugin();
    mgr.registerPlugin(mock);
    assert(mgr.selectActivePlugin("mock_playback"));

    int startedCount = 0;
    bool paused = false;
    bool seekConfirmed = false;
    bool errorCaught = false;
    bool disconnected = false;

    QObject::connect(&mgr, &PlaybackManager::playbackStarted, [&](const PlaybackTrackInfo& tr) {
        if (tr.title == "Test Track") ++startedCount;
    });
    QObject::connect(&mgr, &PlaybackManager::playbackPaused, [&](uint64_t) {
        paused = true;
    });
    QObject::connect(&mgr, &PlaybackManager::playbackPositionChanged, [&](uint64_t pos, uint64_t) {
        if (pos >= 45000) seekConfirmed = true;
    });
    QObject::connect(&mgr, &PlaybackManager::playbackFailed, [&](const QString& code, const QString&) {
        if (code == "MOCK_TRACK_ERROR") errorCaught = true;
    });
    QObject::connect(&mgr, &PlaybackManager::pluginDisconnected, [&](const QString&) {
        disconnected = true;
    });

    TrackItemData tr;
    tr.trackId = "7ouMYWpwJ422jRcDASZB7P";
    tr.title = "Test Track";
    tr.artist = "Test Artist";
    tr.durationMs = 120000;
    tr.service = "MockSpotify";

    mgr.playTrack(tr);

    QTimer::singleShot(250, [&]() {
        assert(startedCount == 1);
        mgr.seekToMs(45000);
    });
    QTimer::singleShot(420, [&]() {
        assert(seekConfirmed);
        mgr.skipNext();
    });
    QTimer::singleShot(550, [&]() {
        assert(startedCount == 2);
        mgr.skipPrevious();
    });
    QTimer::singleShot(680, [&]() {
        assert(startedCount == 3);
        mgr.pause();
    });
    QTimer::singleShot(800, [&]() {
        assert(paused);
        TrackItemData bad = tr;
        bad.title = "FAIL_TEST";
        mgr.playTrack(bad);
    });
    QTimer::singleShot(1050, [&]() {
        assert(errorCaught);
        mock->simulateDisconnect("Simulated disconnect");
        assert(disconnected);
        std::cout << "[PASS] All MockPlaybackPlugin contract checks (including Next/Previous) succeeded.\n";
        app.quit();
    });

    return app.exec();
}
