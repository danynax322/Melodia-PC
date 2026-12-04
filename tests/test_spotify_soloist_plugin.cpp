#include "SpotifySoloistPlugin.h"

#include <QCoreApplication>
#include <QTest>
#include <QDateTime>
#include <QSignalSpy>
#include <utility>

class SoloistPluginTest : public QObject {
    Q_OBJECT

private slots:
    void confirmsOnlyMatchingPlayingTrack();
    void cancelsPlayBeforeLogin();
    void queriesAuthorizationAfterEachConnection();
    void retriesPendingPlayAfterFailedExchange();
    void retriesAnAcknowledgedTrackStuckInBuffering();
    void adoptsExternallyStartedTrack();
    void advancesManagedQueueAfterSoloistAutoplay();
    void dropsStaleSnapshotsAndDoesNotAdvanceOnDisconnect();
};

void SoloistPluginTest::confirmsOnlyMatchingPlayingTrack() {
    QJsonArray events;
    QJsonArray sent;
    SpotifySoloistPlugin plugin([&](const QJsonArray& commands) {
        for (const auto& command : commands) sent.append(command);
        return QJsonObject{{"ok", true}, {"events", std::exchange(events, QJsonArray{})}};
    });
    const auto commandsInclude = [&](const QString& name) {
        for (const auto& command : sent) {
            if (command.toObject().value("command").toString() == name) return true;
        }
        return false;
    };

    int confirmations = 0;
    uint64_t confirmedId = 0;
    connect(&plugin, &IPlaybackPlugin::playbackStarted, this,
            [&](const PlaybackTrackInfo&, uint64_t id) { ++confirmations; confirmedId = id; });
    plugin.initialize({}, 1);
    PlaybackTrackInfo track;
    track.trackId = "0123456789012345678901";
    plugin.play(track, 2);
    events.append(QJsonObject{{"type", "auth_state"}, {"logged_in", true}, {"is_active", false}});
    QTRY_VERIFY(commandsInclude("activate"));
    QVERIFY(!commandsInclude("play"));
    events.append(QJsonObject{{"type", "command_result"}, {"command", "activate"}});
    events.append(QJsonObject{{"type", "device_changed"}, {"is_active", true}});
    QTRY_VERIFY(commandsInclude("play"));
    QCOMPARE(confirmations, 0);

    const auto snapshot = [](const QString& id) {
        return QJsonObject{{"type", "playback_state"}, {"status", "playing"}, {"is_active", true},
                           {"item", QJsonObject{{"uri", "spotify:track:" + id}}}};
    };
    events.append(QJsonObject{{"type", "command_result"}, {"command", "play"}});
    events.append(snapshot("9999999999999999999999"));
    QTest::qWait(250);
    QCOMPARE(confirmations, 0);
    events.append(snapshot(track.trackId));
    QTRY_COMPARE(confirmations, 1);
    QCOMPARE(confirmedId, uint64_t{2});

    plugin.disconnectPlugin(3);
    QTRY_VERIFY(commandsInclude("pause"));
}

void SoloistPluginTest::cancelsPlayBeforeLogin() {
    bool sentPlay = false;
    QJsonArray events;
    SpotifySoloistPlugin plugin([&](const QJsonArray& commands) {
        for (const auto& command : commands) {
            sentPlay |= command.toObject().value("command").toString() == "play";
        }
        return QJsonObject{{"ok", true}, {"events", std::exchange(events, QJsonArray{})}};
    });
    plugin.initialize({}, 1);
    PlaybackTrackInfo track;
    track.trackId = "0123456789012345678901";
    plugin.play(track, 2);
    plugin.cancelRequest(2);
    events.append(QJsonObject{{"type", "auth_state"}, {"logged_in", true}});
    QTRY_VERIFY(plugin.isAvailable());
    QTest::qWait(250);
    QVERIFY(!sentPlay);
}

void SoloistPluginTest::queriesAuthorizationAfterEachConnection() {
    QJsonArray events;
    int authQueries = 0;
    SpotifySoloistPlugin plugin([&](const QJsonArray& commands) {
        for (const auto& command : commands) {
            if (command.toObject().value("command").toString() == "get_auth_state") {
                ++authQueries;
                events.append(QJsonObject{{"type", "auth_state"}, {"logged_in", true}});
            }
        }
        return QJsonObject{{"ok", true}, {"events", std::exchange(events, QJsonArray{})}};
    });
    plugin.initialize({}, 1);
    events.append(QJsonObject{{"type", "connection_opened"}});
    QTRY_VERIFY(plugin.isAvailable());
    QCOMPARE(authQueries, 1);

    events.append(QJsonObject{{"type", "connection_lost"}});
    QTRY_VERIFY(!plugin.isAvailable());
    events.append(QJsonObject{{"type", "connection_opened"}});
    QTRY_VERIFY(plugin.isAvailable());
    QCOMPARE(authQueries, 2);
}

void SoloistPluginTest::retriesPendingPlayAfterFailedExchange() {
    bool healthy = true;
    int playCommands = 0;
    QJsonArray events;
    SpotifySoloistPlugin plugin([&](const QJsonArray& commands) {
        for (const auto& command : commands) {
            if (command.toObject().value("command").toString() == "play") ++playCommands;
        }
        return QJsonObject{{"ok", healthy}, {"events", std::exchange(events, QJsonArray{})}};
    });
    QSignalSpy started(&plugin, &IPlaybackPlugin::playbackStarted);
    QSignalSpy failed(&plugin, &IPlaybackPlugin::playbackFailed);
    QSignalSpy stopped(&plugin, &IPlaybackPlugin::playbackStopped);
    plugin.initialize({}, 1);
    const QJsonObject authorized{{"type", "auth_state"}, {"logged_in", true}, {"is_active", true}};
    events.append(authorized);
    QTRY_VERIFY(plugin.isAvailable());

    PlaybackTrackInfo track;
    track.trackId = "0123456789012345678901";
    plugin.play(track, 2);
    QTRY_COMPARE(playCommands, 1);
    healthy = false;
    QTRY_VERIFY(!plugin.isAvailable());
    QCOMPARE(failed.size(), 0);
    QCOMPARE(stopped.size(), 0);

    healthy = true;
    events.append(authorized);
    QTRY_COMPARE(playCommands, 2);
    events.append(QJsonObject{{"type", "command_result"}, {"command", "play"}});
    events.append(QJsonObject{{"type", "playback_state"}, {"status", "playing"}, {"is_active", true},
                              {"item", QJsonObject{{"uri", "spotify:track:" + track.trackId}}}});
    QTRY_COMPARE(started.size(), 1);
    QCOMPARE(started.first().at(1).toULongLong(), quint64{2});
    QCOMPARE(failed.size(), 0);
    QCOMPARE(stopped.size(), 0);
}

void SoloistPluginTest::retriesAnAcknowledgedTrackStuckInBuffering() {
    PlaybackTrackInfo track;
    track.trackId = "0123456789012345678901";
    const auto uri = "spotify:track:" + track.trackId;
    QJsonArray events;
    int playCommands = 0;
    SpotifySoloistPlugin plugin([&](const QJsonArray& commands) {
        for (const auto& command : commands) {
            if (command.toObject().value("command").toString() != "play") continue;
            ++playCommands;
            events.append(QJsonObject{{"type", "command_result"}, {"command", "play"}});
        }
        if (playCommands) {
            events.append(QJsonObject{{"type", "playback_state"},
                {"status", playCommands == 1 ? "buffering" : "playing"},
                {"item", QJsonObject{{"uri", uri}}}, {"is_active", true}});
        }
        return QJsonObject{{"ok", true}, {"events", std::exchange(events, QJsonArray{})}};
    });
    QSignalSpy started(&plugin, &IPlaybackPlugin::playbackStarted);
    plugin.initialize({}, 1);
    events.append(QJsonObject{{"type", "auth_state"}, {"logged_in", true}, {"is_active", true}});
    QTRY_VERIFY(plugin.isAvailable());
    plugin.play(track, 2);
    QTRY_COMPARE_WITH_TIMEOUT(started.size(), 1, 9500);
    QCOMPARE(playCommands, 2);
    QCOMPARE(started.first().at(1).toULongLong(), quint64{2});
}

void SoloistPluginTest::adoptsExternallyStartedTrack() {
    QJsonArray events;
    bool sentPause = false;
    SpotifySoloistPlugin plugin([&](const QJsonArray& commands) {
        for (const auto& command : commands) {
            sentPause |= command.toObject().value("command").toString() == "pause";
        }
        return QJsonObject{{"ok", true}, {"events", std::exchange(events, QJsonArray{})}};
    });
    connect(&plugin, &SpotifySoloistPlugin::externalPlaybackAvailable,
            &plugin, &SpotifySoloistPlugin::adoptExternalPlayback);
    QString currentUri;
    connect(&plugin, &IPlaybackPlugin::playbackStarted, this,
            [&](const PlaybackTrackInfo& track, uint64_t) { currentUri = track.spotifyUri; });

    plugin.initialize({}, 1);
    events.append(QJsonObject{{"type", "auth_state"}, {"logged_in", true}, {"is_active", true}});
    const QString uri = QStringLiteral("spotify:track:0123456789012345678901");
    events.append(QJsonObject{{"type", "playback_state"}, {"status", "playing"}, {"is_active", true},
                              {"item", QJsonObject{{"uri", uri}}}});
    QTRY_COMPARE(currentUri, uri);
    plugin.togglePlayPause(2);
    QTRY_VERIFY(sentPause);
}

void SoloistPluginTest::advancesManagedQueueAfterSoloistAutoplay() {
    QJsonArray events;
    QStringList commands;
    SpotifySoloistPlugin plugin([&](const QJsonArray& outgoing) {
        for (const auto& command : outgoing) commands.append(command.toObject().value("command").toString());
        return QJsonObject{{"ok", true}, {"events", std::exchange(events, QJsonArray{})}};
    });
    int ended = 0;
    int starts = 0;
    connect(&plugin, &IPlaybackPlugin::playbackStopped, this, [&] { ++ended; });
    connect(&plugin, &IPlaybackPlugin::playbackStarted, this,
            [&](const PlaybackTrackInfo&, uint64_t) { ++starts; });
    plugin.initialize({}, 1);
    PlaybackTrackInfo requested;
    requested.trackId = "0123456789012345678901";
    plugin.play(requested, 2);
    events.append(QJsonObject{{"type", "auth_state"}, {"logged_in", true}, {"is_active", true}});
    QTRY_VERIFY(commands.contains("play"));

    const auto snapshot = [](const QString& trackId, const QString& status, int position) {
        return QJsonObject{
            {"type", "playback_state"}, {"status", status}, {"is_active", true},
            {"item", QJsonObject{{"uri", "spotify:track:" + trackId},
                {"decorations", QJsonObject{{"identity", QJsonObject{{"name", "Track"}}},
                                            {"playback", QJsonObject{{"duration_ms", 10000}}}}}}},
            {"position", QJsonObject{{"position_ms", position}}}
        };
    };
    events.append(QJsonObject{{"type", "command_result"}, {"command", "play"}});
    events.append(snapshot(requested.trackId, "playing", 8200));
    QTRY_COMPARE(starts, 1);

    events.append(snapshot(requested.trackId, "buffering", 10000));
    events.append(snapshot("9999999999999999999999", "buffering", 0));
    QTRY_COMPARE(ended, 1);
    QTRY_VERIFY(commands.contains("pause"));
    events.append(snapshot("9999999999999999999999", "buffering", 0));
    QTRY_VERIFY(events.isEmpty());
    QCOMPARE(ended, 1);
    QCOMPARE(starts, 1);
}

void SoloistPluginTest::dropsStaleSnapshotsAndDoesNotAdvanceOnDisconnect() {
    QJsonArray events;
    SpotifySoloistPlugin plugin([&](const QJsonArray&) {
        return QJsonObject{{"ok", true}, {"events", std::exchange(events, QJsonArray{})}};
    });
    QSignalSpy started(&plugin, &IPlaybackPlugin::playbackStarted);
    QSignalSpy ended(&plugin, &IPlaybackPlugin::playbackStopped);
    plugin.initialize({}, 1);
    events.append(QJsonObject{{"type", "auth_state"}, {"logged_in", true}, {"is_active", true}});
    QTRY_VERIFY(plugin.isAvailable());

    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto snapshot = [](const QString& uri, QString status, int position, qint64 timestamp) {
        return QJsonObject{{"type", "playback_state"}, {"status", status}, {"is_active", true},
            {"item", QJsonObject{{"uri", uri}, {"decorations",
                QJsonObject{{"identity", QJsonObject{{"name", "Track"}}},
                            {"playback", QJsonObject{{"duration_ms", 10000}}}}}}},
            {"position", QJsonObject{{"position_ms", position}, {"timestamp_ms", timestamp}, {"speed", 1}}}};
    };
    PlaybackTrackInfo old;
    old.trackId = "0123456789012345678901";
    const auto oldUri = "spotify:track:" + old.trackId;
    PlaybackTrackInfo next;
    next.trackId = "9999999999999999999999";
    const auto nextUri = "spotify:track:" + next.trackId;
    const auto accept = QJsonObject{{"type", "command_result"}, {"command", "play"}};
    plugin.play(old, 2);
    events.append(accept);
    events.append(snapshot(oldUri, "playing", 8000, now - 100));
    QTRY_COMPARE(started.size(), 1);
    plugin.play(next, 3);
    events.append(accept);
    events.append(snapshot(nextUri, "playing", 100, now));
    events.append(snapshot(oldUri, "playing", 9990, now - 25));
    events.append(snapshot(oldUri, "paused", 10000, 0));
    events.append(QJsonObject{{"type", "connection_lost"}});
    QTRY_VERIFY(!plugin.isAvailable());
    QCOMPARE(started.size(), 2);
    QCOMPARE(ended.size(), 0);

    events.append(QJsonObject{{"type", "auth_state"}, {"logged_in", true}, {"is_active", true}});
    events.append(snapshot(nextUri, "playing", 100, now - 15000));
    QTRY_COMPARE(started.size(), 3);
    events.append(snapshot({}, "idle", 0, 0));
    QTRY_VERIFY(events.isEmpty());
    QCOMPARE(ended.size(), 0);
}

QTEST_GUILESS_MAIN(SoloistPluginTest)
#include "test_spotify_soloist_plugin.moc"
