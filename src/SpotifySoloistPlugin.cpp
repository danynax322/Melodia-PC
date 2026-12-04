#include "SpotifySoloistPlugin.h"

#include <QDateTime>
#include <utility>

namespace {
QString entityName(const QJsonObject& entity) {
    return entity.value("decorations").toObject().value("identity").toObject().value("name").toString();
}

PlaybackTrackInfo parseTrack(const QJsonObject& item) {
    PlaybackTrackInfo track;
    track.spotifyUri = item.value("uri").toString();
    track.trackId = PlaybackTrackInfo::extractCleanSpotifyId({}, track.spotifyUri);
    track.url = track.spotifyUri;
    track.title = entityName(item);
    track.service = QStringLiteral("Spotify");

    const auto decorations = item.value("decorations").toObject();
    const auto album = decorations.value("parent").toObject().value("entity").toObject();
    track.album = entityName(album);
    const auto albumUri = album.value("uri").toString();
    if (albumUri.startsWith("spotify:album:")) track.albumId = albumUri.mid(14);
    QStringList artists;
    for (const auto& creator : decorations.value("creators").toArray()) {
        const auto name = entityName(creator.toObject().value("entity").toObject());
        if (!name.isEmpty()) artists.append(name);
    }
    track.artist = artists.join(QStringLiteral(", "));
    const auto covers = decorations.value("visual_identity").toObject().value("cover").toArray();
    if (!covers.isEmpty()) track.coverUrl = covers.at(0).toObject().value("url").toString();
    track.durationMs = qMax<qint64>(0, decorations.value("playback").toObject().value("duration_ms").toInteger());
    return track;
}
}

SpotifySoloistPlugin::SpotifySoloistPlugin(Exchange exchange, QObject* parent)
    : IPlaybackPlugin(parent), m_exchange(std::move(exchange)) {
    m_timer.setInterval(125);
    connect(&m_timer, &QTimer::timeout, this, &SpotifySoloistPlugin::exchangeEvents);
}

void SpotifySoloistPlugin::initialize(const QVariantMap&, uint64_t requestId) {
    connectPlugin(requestId);
}

void SpotifySoloistPlugin::connectPlugin(uint64_t requestId) {
    if (!m_timer.isActive()) m_timer.start();
    if (m_state.isConnected) emit pluginReady(pluginId(), requestId);
}

void SpotifySoloistPlugin::shutdown() {
    m_timer.stop();
    m_commands = {};
}

void SpotifySoloistPlugin::disconnectPlugin(uint64_t) {
    m_commands = {};
    cancelRequest(m_pendingPlay);
    if (m_selected && m_state.isConnected) send("pause");
    m_selected = false;
    m_managesQueue = false;
    m_managedTrackUri.clear();
    m_supersededUri.clear();
    m_lastPlaying = {};
}

void SpotifySoloistPlugin::play(const PlaybackTrackInfo& track, uint64_t requestId) {
    const auto id = PlaybackTrackInfo::extractCleanSpotifyId(track.trackId, track.spotifyUri);
    if (id.isEmpty()) {
        emit playbackFailed("INVALID_SPOTIFY_URI", "У трека отсутствует допустимый Spotify URI", requestId);
        return;
    }
    m_selected = true;
    m_managesQueue = true;
    if (!m_managedTrackUri.isEmpty()) m_supersededUri = m_managedTrackUri;
    else if (!m_state.currentTrack.spotifyUri.isEmpty()) m_supersededUri = m_state.currentTrack.spotifyUri;
    m_managedTrackUri.clear();
    m_lastPlaying = {};
    m_requestedTrack = track;
    m_requestedTrack.spotifyUri = QStringLiteral("spotify:track:") + id;
    m_pendingPlay = requestId;
    m_pendingCommand = "play";
    m_playDispatched = false;
    m_activationRequested = false;
    m_playAccepted = false;
    m_requestedTrackBuffering.invalidate();
    m_retriedBufferedPlay = false;
    m_pendingDeadline.start();
    dispatchPendingPlay();
}

void SpotifySoloistPlugin::dispatchPendingPlay() {
    if (!m_pendingPlay || m_playDispatched || !m_state.isConnected) return;
    if (!m_deviceActive) {
        if (!m_activationRequested) {
            m_activationRequested = true;
            send("activate");
        }
        return;
    }
    m_playDispatched = true;
    send("play", {{"uri", m_requestedTrack.spotifyUri}});
}

void SpotifySoloistPlugin::pause(uint64_t requestId) { control("pause", requestId); }
void SpotifySoloistPlugin::resume(uint64_t requestId) { control("play", requestId); }
void SpotifySoloistPlugin::togglePlayPause(uint64_t requestId) {
    if (m_pendingPlay) {
        const bool dispatched = m_playDispatched;
        cancelRequest(m_pendingPlay);
        if (!dispatched) {
            emit playbackPaused(m_state.positionMs);
            return;
        }
        pause(requestId);
        return;
    }
    if (m_state.isPlaying) pause(requestId);
    else resume(requestId);
}

void SpotifySoloistPlugin::seek(uint64_t positionMs, uint64_t requestId) {
    control("seek", requestId, {{"position_ms", static_cast<qint64>(positionMs)}});
}
void SpotifySoloistPlugin::skipNext(uint64_t requestId) { skip("skip_next", requestId); }
void SpotifySoloistPlugin::skipPrevious(uint64_t requestId) { skip("skip_prev", requestId); }

void SpotifySoloistPlugin::skip(const QString& command, uint64_t requestId) {
    if (!m_state.isConnected) {
        control(command, requestId);
        return;
    }
    m_pendingPlay = requestId;
    m_pendingCommand = command;
    m_skipFromUri = m_state.currentTrack.spotifyUri;
    m_playDispatched = true;
    m_playAccepted = false;
    m_pendingDeadline.start();
    send(command);
}

void SpotifySoloistPlugin::cancelRequest(uint64_t requestId) {
    if (requestId == 0 || requestId != m_pendingPlay) return;
    m_pendingPlay = 0;
    m_playDispatched = false;
    m_playAccepted = false;
    m_requestedTrackBuffering.invalidate();
    m_activationRequested = false;
    // A replacement may arrive before the next exchange with the transport.
    QJsonArray remaining;
    for (const auto& entry : m_commands) {
        const auto command = entry.toObject();
        const auto name = command.value("command").toString();
        if (name != m_pendingCommand && name != "activate") remaining.append(entry);
    }
    m_commands = remaining;
    m_pendingCommand.clear();
}

void SpotifySoloistPlugin::setVolumePercent(int percent) {
    m_volume = qBound(0, percent, 100);
    if (m_selected && m_state.isConnected && m_deviceActive && !m_pendingPlay) {
        send("set_volume", {{"volume", m_volume}});
    }
}

void SpotifySoloistPlugin::adoptExternalPlayback() {
    if (m_selected || !m_state.isPlaying || m_state.currentTrack.spotifyUri.isEmpty()) return;
    m_selected = true;
    emit playbackStarted(m_state.currentTrack, 0);
    emit playbackPositionChanged(m_state.positionMs, m_state.durationMs);
}

void SpotifySoloistPlugin::control(const QString& command, uint64_t requestId, QJsonObject fields) {
    if (!m_state.isConnected) {
        emit playbackFailed(command == "seek" ? "SEEK_SOLOIST_OFFLINE" : "SOLOIST_OFFLINE",
                            "Подключите Spotify Soloist в настройках Melodia.", requestId);
        return;
    }
    send(command, std::move(fields));
}

void SpotifySoloistPlugin::send(const QString& command, QJsonObject fields) {
    fields.insert("type", "command");
    fields.insert("command", command);
    m_commands.append(fields);
}

void SpotifySoloistPlugin::exchangeEvents() {
    if (m_state.isConnected && m_selected &&
        (!m_snapshotRequest.isValid() || m_snapshotRequest.elapsed() >= 750)) {
        m_snapshotRequest.start();
        send("get_state");
    }
    const auto result = m_exchange(std::exchange(m_commands, QJsonArray{}));
    m_transportHealthy = result.value("ok").toBool();
    if (!m_transportHealthy) setConnected(false);
    for (const auto& event : result.value("events").toArray()) handleEvent(event.toObject());

    const int timeout = m_pendingCommand == "play" ? (m_retriedBufferedPlay ? 23000 : 15000) : 8000;
    // A failed exchange can occur between a disconnect and the next auth_state.
    // Keep an explicit play pending until its original deadline across that gap.
    if (m_pendingPlay && m_pendingDeadline.elapsed() >= timeout) {
        const auto requestId = m_pendingPlay;
        const QString message = !m_transportHealthy
            ? QStringLiteral("Транспорт Soloist недоступен. Проверьте Python-зависимости Melodia.")
            : m_state.isConnected
                ? (m_playDispatched
                       ? QStringLiteral("Spotify Soloist не подтвердил воспроизведение трека.")
                       : QStringLiteral("Spotify Soloist не стал активным устройством Connect."))
                : QStringLiteral("Подключите Spotify Soloist в настройках Melodia.");
        cancelRequest(requestId);
        emit playbackFailed("SOLOIST_PLAY_TIMEOUT", message, requestId);
    }
}

void SpotifySoloistPlugin::setConnected(bool connected) {
    if (m_state.isConnected == connected) return;
    if (connected) {
        m_state.isConnected = true;
        m_state.status = PluginPlaybackStatus::Idle;
        m_state.capabilities = {true, true, false, false, false, true, true, false};
        emit pluginReady(pluginId(), 0);
        dispatchPendingPlay();
    } else {
        const bool pendingOnOldConnection = m_playDispatched || m_activationRequested;
        m_commands = {};
        m_deviceActive = false;
        m_state = {};
        m_lastPlaying = {};
        m_latestPositionTimestamp = 0;
        if (pendingOnOldConnection && m_pendingCommand != "play") cancelRequest(m_pendingPlay);
        else if (pendingOnOldConnection) {
            // Recover only the last explicit play. Keep its original deadline across reconnects.
            m_playDispatched = false;
            m_activationRequested = false;
            m_playAccepted = false;
        }
        if (m_selected) emit pluginDisconnected("Соединение с Spotify Soloist потеряно");
    }
    emit capabilitiesChanged(m_state.capabilities);
}

void SpotifySoloistPlugin::handleEvent(const QJsonObject& event) {
    const auto type = event.value("type").toString();
    if (type == "connection_lost") {
        emit transportAvailable(false);
        setConnected(false);
    } else if (type == "connection_opened") {
        emit transportAvailable(true);
        send("get_auth_state");
    } else if (type == "auth_state") {
        m_deviceActive = event.value("is_active").toBool();
        const auto authorized = event.value("logged_in").toBool();
        emit authorizationChanged(authorized);
        setConnected(authorized);
    } else if (type == "playback_state" && m_state.isConnected) {
        updatePlayback(event);
    } else if (m_state.isConnected && type == "device_changed") {
        m_deviceActive = event.value("is_active").toBool();
        if (m_pendingCommand == "play") dispatchPendingPlay();
        if (m_commands.isEmpty()) send("get_state");
    } else if (m_state.isConnected && (type == "track_changed" || type == "playback_changed")) {
        if (m_commands.isEmpty()) send("get_state");
    } else if (type == "volume_changed" && m_selected) {
        emit volumeSynced(qBound(0, event.value("volume").toInt(), 100));
    } else if (type == "command_result" && m_playDispatched &&
               event.value("command").toString() == m_pendingCommand) {
        m_playAccepted = true;
        send("get_state");
    } else if (type == "command_result" && event.value("command").toString() == "activate" &&
               m_activationRequested) {
        send("get_state");
    } else if (type == "error" && m_selected) {
        const auto requestId = m_pendingPlay;
        cancelRequest(requestId);
        const auto detail = event.value("message").toString().simplified().left(200);
        emit playbackFailed("SOLOIST_COMMAND", detail.isEmpty() ? QStringLiteral("Spotify Soloist отклонил команду.")
                            : QStringLiteral("Spotify Soloist: %1").arg(detail), requestId);
    }
}

void SpotifySoloistPlugin::updatePlayback(const QJsonObject& event) {
    const auto previous = m_state;
    const auto status = event.value("status").toString();
    const auto position = event.value("position").toObject();
    const qint64 timestamp = position.value("timestamp_ms").toInteger();
    if (timestamp > 0 && timestamp < m_latestPositionTimestamp) return;
    auto track = parseTrack(event.value("item").toObject());
    const auto reportedPosition = static_cast<uint64_t>(qMax<qint64>(0, position.value("position_ms").toInteger()));
    const bool reachedEnd = m_lastPlaying.durationMs > 0 &&
        m_lastPlaying.positionMs + 1500 >= m_lastPlaying.durationMs;
    if (m_managesQueue && !m_pendingPlay && !m_managedTrackUri.isEmpty() && !reachedEnd &&
        track.spotifyUri != m_managedTrackUri && track.spotifyUri == m_supersededUri) return;
    m_deviceActive = event.value("is_active").toBool();
    if (m_pendingCommand == "play") dispatchPendingPlay();
    m_state.isPlaying = m_deviceActive && status == "playing";
    m_state.status = m_state.isPlaying ? PluginPlaybackStatus::Playing
        : status == "paused" && m_deviceActive ? PluginPlaybackStatus::Paused
        : status == "buffering" && m_deviceActive ? PluginPlaybackStatus::Buffering
        : PluginPlaybackStatus::Idle;
    if (m_pendingPlay && track.spotifyUri == m_requestedTrack.spotifyUri && track.title.isEmpty()) {
        track = m_requestedTrack;
    }
    m_state.currentTrack = track;
    m_state.durationMs = track.durationMs;

    const qint64 elapsed = timestamp > 0 ? qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - timestamp) : 0;
    const auto estimated = position.value("position_ms").toInteger()
        + static_cast<qint64>(elapsed * position.value("speed").toDouble());
    m_state.positionMs = static_cast<uint64_t>(qMax<qint64>(0, estimated));
    if (m_state.durationMs > 0) m_state.positionMs = qMin(m_state.positionMs, m_state.durationMs);

    const auto actions = event.value("available_actions").toObject();
    m_state.capabilities.canSeek = actions.contains("seek");
    m_state.capabilities.canSkipNext = actions.contains("skip_next");
    m_state.capabilities.canSkipPrevious = actions.contains("skip_prev");

    if (!m_selected) {
        if (m_state.isPlaying && !track.spotifyUri.isEmpty() &&
            (!previous.isPlaying || track.spotifyUri != previous.currentTrack.spotifyUri)) {
            emit externalPlaybackAvailable();
        }
        return;
    }
    if (m_state.capabilities != previous.capabilities) emit capabilitiesChanged(m_state.capabilities);
    const bool matchingManagedTrack = !m_managedTrackUri.isEmpty() && track.spotifyUri == m_managedTrackUri;
    const bool nextTrackLoading = m_deviceActive && !matchingManagedTrack && !track.spotifyUri.isEmpty() &&
        (status == "buffering" || status == "playing");
    const bool endedInPlace = m_deviceActive && matchingManagedTrack && track.durationMs > 0 &&
        reportedPosition >= track.durationMs - qMin<uint64_t>(250, track.durationMs) &&
        (status == "idle" || status == "paused");
    const bool naturalEnd = m_managesQueue && !m_pendingPlay && !m_managedTrackUri.isEmpty() &&
        ((reachedEnd && nextTrackLoading) || endedInPlace);
    if (naturalEnd) {
        m_managesQueue = false;
        m_managedTrackUri.clear();
        m_lastPlaying = {};
        emit playbackStopped();
        if (m_selected && !m_pendingPlay && nextTrackLoading) send("pause");
        return;
    }
    // Completion uses provider anchors. Wall-clock interpolation can keep moving during a dropout.
    if (!m_pendingPlay && matchingManagedTrack && m_deviceActive && (m_state.isPlaying || status == "buffering")) {
        m_lastPlaying = m_state;
        m_lastPlaying.positionMs = reportedPosition;
        if (timestamp > 0) m_latestPositionTimestamp = timestamp;
    }

    if (m_pendingPlay) {
        const bool matches = m_pendingCommand == "play" ? track.spotifyUri == m_requestedTrack.spotifyUri
            : track.spotifyUri != m_skipFromUri || (m_pendingCommand == "skip_prev" && m_state.positionMs <= 2000);
        const bool waitingForAudio = m_pendingCommand == "play" && m_playAccepted &&
            m_deviceActive && matches && status == "buffering" && reportedPosition == 0;
        if (!waitingForAudio) {
            m_requestedTrackBuffering.invalidate();
        } else if (!m_retriedBufferedPlay) {
            if (!m_requestedTrackBuffering.isValid()) m_requestedTrackBuffering.start();
            if (m_requestedTrackBuffering.elapsed() >= 7000) {
                // Acknowledgment only confirms dispatch. Retry once when the requested recording
                // has stayed in the provider's buffering state without advancing.
                m_retriedBufferedPlay = true;
                m_playAccepted = false;
                send("play", {{"uri", m_requestedTrack.spotifyUri}});
            }
        }
        if (m_playAccepted && m_state.isPlaying && !track.spotifyUri.isEmpty() && matches) {
            const auto requestId = m_pendingPlay;
            const bool skipped = m_pendingCommand != "play";
            if (m_managesQueue) {
                if (!m_managedTrackUri.isEmpty() && !matchingManagedTrack) m_supersededUri = m_managedTrackUri;
                m_managedTrackUri = track.spotifyUri;
                m_lastPlaying = m_state;
                m_lastPlaying.positionMs = reportedPosition;
                if (timestamp > 0) m_latestPositionTimestamp = timestamp;
            }
            cancelRequest(requestId);
            if (skipped) emit trackChanged(track);
            else send("set_volume", {{"volume", m_volume}});
            emit playbackStarted(track, requestId);
        }
    } else if (m_state.isPlaying && !track.spotifyUri.isEmpty()) {
        const bool changedSinceSnapshot = track.spotifyUri != previous.currentTrack.spotifyUri;
        if (m_managesQueue && !m_managedTrackUri.isEmpty() && !matchingManagedTrack) {
            m_managesQueue = false;
            m_managedTrackUri.clear();
            m_lastPlaying = {};
        }
        if (changedSinceSnapshot) emit trackChanged(track);
        if (changedSinceSnapshot || !previous.isPlaying) emit playbackStarted(track, 0);
    } else if (previous.isPlaying) {
        if (status != "buffering") emit playbackPaused(m_state.positionMs);
    }
    emit playbackPositionChanged(m_state.positionMs, m_state.durationMs);
}
