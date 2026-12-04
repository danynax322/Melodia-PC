#include "MockPlaybackPlugin.h"

MockPlaybackPlugin::MockPlaybackPlugin(QObject* parent) : IPlaybackPlugin(parent) {
    m_caps.canPlay = true;
    m_caps.canPause = true;
    m_caps.canSeek = true;
    m_caps.canSkipNext = true;
    m_caps.canSkipPrevious = true;
    m_caps.canReadPosition = true;
    m_caps.canReadMetadata = true;
    m_caps.canReadLibrary = false;

    m_tickTimer = new QTimer(this);
    m_tickTimer->setInterval(200);
    connect(m_tickTimer, &QTimer::timeout, this, &MockPlaybackPlugin::onProgressTick);
}

MockPlaybackPlugin::~MockPlaybackPlugin() {
    shutdown();
}

void MockPlaybackPlugin::initialize(const QVariantMap& config, uint64_t requestId) {
    m_latestRequestId.store(requestId);
    m_latencyMs = qBound(10, config.value("latency_ms", 120).toInt(), 3000);
    m_available = config.value("available", true).toBool();

    if (config.contains("can_seek")) {
        m_caps.canSeek = config.value("can_seek").toBool();
    }

    QTimer::singleShot(m_latencyMs, this, [this, requestId]() {
        if (m_latestRequestId.load() != requestId) return;
        emit debugLog(QString("[MockPlugin] Инициализирован (latency=%1 мс, canSeek=%2)")
                          .arg(m_latencyMs)
                          .arg(m_caps.canSeek ? "true" : "false"));
        emit capabilitiesChanged(m_caps);
        emit pluginReady(pluginId(), requestId);
    });
}

void MockPlaybackPlugin::shutdown() {
    m_latestRequestId.fetch_add(1);
    if (m_tickTimer) m_tickTimer->stop();
    m_isPlaying = false;
    m_connected = false;
}

void MockPlaybackPlugin::connectPlugin(uint64_t requestId) {
    m_latestRequestId.store(requestId);
    QTimer::singleShot(m_latencyMs, this, [this, requestId]() {
        if (m_latestRequestId.load() != requestId) return;
        if (!m_available) {
            emit playbackFailed("PLUGIN_UNAVAILABLE", "MockPlaybackPlugin отключён в конфигурации", requestId);
            return;
        }
        m_connected = true;
        emit debugLog("[MockPlugin] Подключение к виртуальной медиасессии установлено");
        emit pluginReady(pluginId(), requestId);
    });
}

void MockPlaybackPlugin::disconnectPlugin(uint64_t requestId) {
    m_latestRequestId.store(requestId);
    if (m_tickTimer) m_tickTimer->stop();
    m_isPlaying = false;
    m_connected = false;
    emit pluginDisconnected("Отключено по запросу пользователя");
}

void MockPlaybackPlugin::play(const PlaybackTrackInfo& track, uint64_t requestId) {
    m_latestRequestId.store(requestId);
    if (m_tickTimer) m_tickTimer->stop();

    QTimer::singleShot(m_latencyMs, this, [this, track, requestId]() {
        if (m_latestRequestId.load() != requestId) return;

        if (!m_available) {
            emit playbackFailed("UNAVAILABLE", "Mock-провайдер недоступен", requestId);
            return;
        }
        if (track.title.contains("FAIL_TEST", Qt::CaseInsensitive)) {
            emit playbackFailed("MOCK_TRACK_ERROR", "Симуляция ошибки запуска композиции", requestId);
            return;
        }

        m_connected = true;
        m_currentTrack = track;
        m_durationMs = (track.durationMs > 0) ? track.durationMs : 180000ULL;
        m_positionMs = 0;
        m_isPlaying = true;

        emit debugLog(QString("[MockPlugin] Старт трека: %1 — %2 (%3 мс)")
                          .arg(track.artist, track.title)
                          .arg(m_durationMs));
        emit trackChanged(m_currentTrack);
        emit playbackStarted(m_currentTrack, requestId);
        emit playbackPositionChanged(m_positionMs, m_durationMs);
        m_tickTimer->start();
    });
}

void MockPlaybackPlugin::pause(uint64_t requestId) {
    m_latestRequestId.store(requestId);
    QTimer::singleShot(40, this, [this, requestId]() {
        if (m_latestRequestId.load() != requestId) return;
        if (!m_caps.canPause) {
            emit playbackFailed("UNSUPPORTED_COMMAND", "Пауза не поддерживается", requestId);
            return;
        }
        m_isPlaying = false;
        m_tickTimer->stop();
        emit playbackPaused(m_positionMs);
    });
}

void MockPlaybackPlugin::resume(uint64_t requestId) {
    m_latestRequestId.store(requestId);
    QTimer::singleShot(40, this, [this, requestId]() {
        if (m_latestRequestId.load() != requestId) return;
        if (!m_caps.canPlay) {
            emit playbackFailed("UNSUPPORTED_COMMAND", "Возобновление не поддерживается", requestId);
            return;
        }
        m_isPlaying = true;
        m_tickTimer->start();
        emit playbackStarted(m_currentTrack, requestId);
    });
}

void MockPlaybackPlugin::togglePlayPause(uint64_t requestId) {
    if (m_isPlaying) {
        pause(requestId);
    } else {
        resume(requestId);
    }
}

void MockPlaybackPlugin::skipNext(uint64_t requestId) {
    m_latestRequestId.store(requestId);
    QTimer::singleShot(40, this, [this, requestId]() {
        if (m_latestRequestId.load() != requestId) return;
        if (!m_caps.canSkipNext) {
            emit playbackFailed("SKIP_UNSUPPORTED", "Переключение вперёд недоступно", requestId);
            return;
        }
        m_positionMs = 0;
        m_isPlaying = true;
        emit playbackStarted(m_currentTrack, requestId);
    });
}

void MockPlaybackPlugin::skipPrevious(uint64_t requestId) {
    m_latestRequestId.store(requestId);
    QTimer::singleShot(40, this, [this, requestId]() {
        if (m_latestRequestId.load() != requestId) return;
        if (!m_caps.canSkipPrevious) {
            emit playbackFailed("SKIP_UNSUPPORTED", "Переключение назад недоступно", requestId);
            return;
        }
        m_positionMs = 0;
        m_isPlaying = true;
        emit playbackStarted(m_currentTrack, requestId);
    });
}

void MockPlaybackPlugin::seek(uint64_t positionMs, uint64_t requestId) {
    m_latestRequestId.store(requestId);
    QTimer::singleShot(50, this, [this, positionMs, requestId]() {
        if (m_latestRequestId.load() != requestId) return;
        if (!m_caps.canSeek) {
            emit playbackPositionChanged(m_positionMs, m_durationMs);
            emit playbackFailed("SEEK_UNSUPPORTED", "Перемотка недоступна для текущей сессии", requestId);
            return;
        }
        m_positionMs = qMin(positionMs, m_durationMs);
        emit debugLog(QString("[MockPlugin] Перемотка на %1 мс").arg(m_positionMs));
        emit playbackPositionChanged(m_positionMs, m_durationMs);
    });
}

PlaybackStateSnapshot MockPlaybackPlugin::getPlaybackState() const {
    PlaybackStateSnapshot snap;
    snap.isConnected = m_connected;
    snap.isPlaying = m_isPlaying;
    snap.positionMs = m_positionMs;
    snap.durationMs = m_durationMs;
    snap.currentTrack = m_currentTrack;
    snap.capabilities = m_caps;
    if (!m_connected) snap.status = PluginPlaybackStatus::Disconnected;
    else if (m_isPlaying) snap.status = PluginPlaybackStatus::Playing;
    else if (!m_currentTrack.title.isEmpty()) snap.status = PluginPlaybackStatus::Paused;
    else snap.status = PluginPlaybackStatus::Idle;
    return snap;
}

void MockPlaybackPlugin::cancelRequest(uint64_t requestId) {
    if (m_latestRequestId.load() == requestId) {
        m_latestRequestId.fetch_add(1);
    }
}

void MockPlaybackPlugin::setSimulatedCapabilities(const PlaybackCapabilities& caps) {
    m_caps = caps;
    emit capabilitiesChanged(m_caps);
}

void MockPlaybackPlugin::simulateExternalTrackChange(const PlaybackTrackInfo& externalTrack) {
    m_currentTrack = externalTrack;
    m_durationMs = (externalTrack.durationMs > 0) ? externalTrack.durationMs : 200000ULL;
    m_positionMs = 0;
    emit trackChanged(m_currentTrack);
    emit playbackPositionChanged(0, m_durationMs);
}

void MockPlaybackPlugin::simulateError(const QString& code, const QString& message) {
    m_isPlaying = false;
    m_tickTimer->stop();
    emit playbackFailed(code, message, m_latestRequestId.load());
}

void MockPlaybackPlugin::simulateDisconnect(const QString& reason) {
    m_isPlaying = false;
    m_connected = false;
    m_tickTimer->stop();
    emit pluginDisconnected(reason);
}

void MockPlaybackPlugin::onProgressTick() {
    if (!m_isPlaying) return;
    m_positionMs += 200;
    if (m_durationMs > 0 && m_positionMs >= m_durationMs) {
        m_positionMs = m_durationMs;
        m_isPlaying = false;
        m_tickTimer->stop();
        emit playbackPositionChanged(m_positionMs, m_durationMs);
        emit playbackStopped();
        return;
    }
    emit playbackPositionChanged(m_positionMs, m_durationMs);
}
