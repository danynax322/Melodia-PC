#include "PlaybackManager.h"
#include <QDateTime>

PlaybackManager::PlaybackManager(QObject* parent) : QObject(parent) {
    m_commandTimeoutTimer = new QTimer(this);
    m_commandTimeoutTimer->setSingleShot(true);
    connect(m_commandTimeoutTimer, &QTimer::timeout, this, &PlaybackManager::onCommandTimeout);
}

PlaybackManager::~PlaybackManager() {
    shutdownAll();
}

uint64_t PlaybackManager::nextRequestId() {
    return m_requestCounter.fetch_add(1) + 1;
}

void PlaybackManager::registerPlugin(IPlaybackPlugin* plugin) {
    if (!plugin) return;
    const QString id = plugin->pluginId();
    if (m_plugins.contains(id)) return;

    plugin->setParent(this);
    m_plugins.insert(id, plugin);

    connect(plugin, &IPlaybackPlugin::debugLog, this, &PlaybackManager::debugLog);

    connect(plugin, &IPlaybackPlugin::pluginReady, this, [this, plugin](const QString& pid, uint64_t) {
        if (m_activePlugin == plugin) {
            emit debugLog(QString("[PlaybackManager] Плагин готов: %1").arg(pid));
        }
    });

    connect(plugin, &IPlaybackPlugin::playbackStarted, this, [this, plugin](const PlaybackTrackInfo& track, uint64_t reqId) {
        if (m_activePlugin != plugin) return;
        if (reqId != 0 && m_activePlayRequestId != 0 && reqId < m_activePlayRequestId) {
            return;
        }
        disarmCommandTimeout();
        emit playbackStarted(track);
    });

    connect(plugin, &IPlaybackPlugin::playbackTrackMismatch, this,
            [this, plugin](const PlaybackTrackInfo& actualTrack, const PlaybackTrackInfo& requestedTrack, uint64_t reqId) {
        if (m_activePlugin != plugin) return;
        if (reqId != 0 && m_activePlayRequestId != 0 && reqId < m_activePlayRequestId) {
            return;
        }
        disarmCommandTimeout();
        emit playbackTrackMismatch(actualTrack, requestedTrack);
    });

    connect(plugin, &IPlaybackPlugin::playbackPaused, this, [this, plugin](uint64_t posMs) {
        if (m_activePlugin != plugin) return;
        disarmCommandTimeout();
        emit playbackPaused(posMs);
    });

    connect(plugin, &IPlaybackPlugin::playbackStopped, this, [this, plugin]() {
        if (m_activePlugin != plugin) return;
        disarmCommandTimeout();
        emit playbackStopped();
    });

    connect(plugin, &IPlaybackPlugin::playbackPositionChanged, this, [this, plugin](uint64_t posMs, uint64_t durMs) {
        if (m_activePlugin != plugin) return;
        if (isSeekTransitionPending()) {
            int64_t diff = static_cast<int64_t>(posMs) - static_cast<int64_t>(m_pendingSeekTargetMs);
            if (diff < -2500 || diff > 2500) {
                return;
            }
            m_seekLockUntilEpochMs = 0;
        }
        emit playbackPositionChanged(posMs, durMs);
    });

    connect(plugin, &IPlaybackPlugin::trackChanged, this, [this, plugin](const PlaybackTrackInfo& track) {
        if (m_activePlugin != plugin) return;
        emit externalTrackChanged(track);
    });

    connect(plugin, &IPlaybackPlugin::playbackFailed, this, [this, plugin](const QString& code, const QString& reason, uint64_t reqId) {
        if (m_activePlugin != plugin) return;
        if (code.startsWith("SEEK_")) {
            m_seekLockUntilEpochMs = 0;
            emit playbackFailed(code, reason);
            return;
        }
        if (reqId != 0 && m_activePlayRequestId != 0 && reqId < m_activePlayRequestId) {
            return;
        }
        disarmCommandTimeout();
        m_seekLockUntilEpochMs = 0;
        emit playbackFailed(code, reason);
    });

    connect(plugin, &IPlaybackPlugin::pluginDisconnected, this, [this, plugin](const QString& reason) {
        if (m_activePlugin != plugin) return;
        disarmCommandTimeout();
        m_seekLockUntilEpochMs = 0;
        emit pluginDisconnected(reason);
    });

    connect(plugin, &IPlaybackPlugin::capabilitiesChanged, this, [this, plugin](const PlaybackCapabilities& caps) {
        if (m_activePlugin != plugin) return;
        emit capabilitiesChanged(caps);
    });
}

bool PlaybackManager::selectActivePlugin(const QString& pluginId) {
    IPlaybackPlugin* target = m_plugins.value(pluginId, nullptr);
    if (!target) {
        emit debugLog(QString("[PlaybackManager] Плагин '%1' не зарегистрирован").arg(pluginId));
        return false;
    }
    if (m_activePlugin == target) {
        return true;
    }

    if (m_activePlugin) {
        disarmCommandTimeout();
        m_activePlugin->cancelRequest(m_activePlayRequestId);
        m_activePlugin->disconnectPlugin(nextRequestId());
    }

    m_activePlugin = target;
    m_seekLockUntilEpochMs = 0;
    emit activePluginChanged(pluginId);
    emit capabilitiesChanged(m_activePlugin->getCapabilities());
    return true;
}

void PlaybackManager::clearActivePlugin() {
    if (!m_activePlugin) return;
    disarmCommandTimeout();
    m_activePlugin->cancelRequest(m_activePlayRequestId);
    m_activePlugin->disconnectPlugin(nextRequestId());
    m_activePlugin = nullptr;
    m_seekLockUntilEpochMs = 0;
    emit activePluginChanged(QString());
}

void PlaybackManager::initializeAll(const QVariantMap& defaultConfig) {
    for (auto it = m_plugins.begin(); it != m_plugins.end(); ++it) {
        it.value()->initialize(defaultConfig, nextRequestId());
    }
}

void PlaybackManager::shutdownAll() {
    disarmCommandTimeout();
    for (auto it = m_plugins.begin(); it != m_plugins.end(); ++it) {
        it.value()->shutdown();
    }
    m_activePlugin = nullptr;
}

uint64_t PlaybackManager::playTrack(const TrackItemData& track) {
    if (!m_activePlugin) return 0;

    if (m_activePlayRequestId != 0) {
        m_activePlugin->cancelRequest(m_activePlayRequestId);
    }

    uint64_t reqId = nextRequestId();
    m_activePlayRequestId = reqId;
    m_seekLockUntilEpochMs = 0;

    PlaybackTrackInfo info = PlaybackTrackInfo::fromTrackItemData(track);
    armCommandTimeout(22000, QString("Запуск композиции «%1 — %2»").arg(info.artist, info.title));
    m_activePlugin->play(info, reqId);
    return reqId;
}

void PlaybackManager::pause() {
    if (!m_activePlugin) return;
    m_activePlugin->pause(nextRequestId());
}

void PlaybackManager::resume() {
    if (!m_activePlugin) return;
    m_activePlugin->resume(nextRequestId());
}

void PlaybackManager::togglePlayPause() {
    if (!m_activePlugin) return;
    m_activePlugin->togglePlayPause(nextRequestId());
}

void PlaybackManager::skipNext() {
    if (!m_activePlugin) return;
    if (m_activePlayRequestId != 0) {
        m_activePlugin->cancelRequest(m_activePlayRequestId);
    }
    uint64_t reqId = nextRequestId();
    m_activePlayRequestId = reqId;
    m_seekLockUntilEpochMs = 0;
    armCommandTimeout(10000, "Переключение на следующий трек Spotify");
    m_activePlugin->skipNext(reqId);
}

void PlaybackManager::skipPrevious() {
    if (!m_activePlugin) return;
    if (m_activePlayRequestId != 0) {
        m_activePlugin->cancelRequest(m_activePlayRequestId);
    }
    uint64_t reqId = nextRequestId();
    m_activePlayRequestId = reqId;
    m_seekLockUntilEpochMs = 0;
    armCommandTimeout(10000, "Переключение на предыдущий трек Spotify");
    m_activePlugin->skipPrevious(reqId);
}

void PlaybackManager::seekToMs(uint64_t positionMs) {
    if (!m_activePlugin) return;
    PlaybackCapabilities caps = m_activePlugin->getCapabilities();
    if (!caps.canSeek) {
        m_seekLockUntilEpochMs = 0;
        PlaybackStateSnapshot snap = m_activePlugin->getPlaybackState();
        emit playbackPositionChanged(snap.positionMs, snap.durationMs);
        emit playbackFailed("SEEK_UNSUPPORTED", "Текущая медиасессия Spotify не поддерживает перемотку");
        return;
    }

    uint64_t reqId = nextRequestId();
    m_activeSeekRequestId = reqId;
    m_pendingSeekTargetMs = positionMs;
    m_seekLockUntilEpochMs = QDateTime::currentMSecsSinceEpoch() + 1400;

    m_activePlugin->seek(positionMs, reqId);
}

void PlaybackManager::stop() {
    if (!m_activePlugin) return;
    disarmCommandTimeout();
    if (m_activePlayRequestId != 0) {
        m_activePlugin->cancelRequest(m_activePlayRequestId);
        m_activePlayRequestId = 0;
    }
    m_seekLockUntilEpochMs = 0;
    m_activePlugin->pause(nextRequestId());
    emit playbackStopped();
}

PlaybackCapabilities PlaybackManager::activeCapabilities() const {
    return m_activePlugin ? m_activePlugin->getCapabilities() : PlaybackCapabilities{};
}

PlaybackStateSnapshot PlaybackManager::activePlaybackState() const {
    return m_activePlugin ? m_activePlugin->getPlaybackState() : PlaybackStateSnapshot{};
}

bool PlaybackManager::isSeekTransitionPending() const {
    if (m_seekLockUntilEpochMs == 0) return false;
    return QDateTime::currentMSecsSinceEpoch() < m_seekLockUntilEpochMs;
}

void PlaybackManager::armCommandTimeout(int timeoutMs, const QString& description) {
    m_pendingTimeoutDesc = description;
    m_commandTimeoutTimer->start(timeoutMs);
}

void PlaybackManager::disarmCommandTimeout() {
    if (m_commandTimeoutTimer->isActive()) {
        m_commandTimeoutTimer->stop();
    }
    m_pendingTimeoutDesc.clear();
}

void PlaybackManager::onCommandTimeout() {
    if (!m_activePlugin) return;
    QString desc = m_pendingTimeoutDesc.isEmpty() ? "Операция воспроизведения" : m_pendingTimeoutDesc;
    emit debugLog(QString("[PlaybackManager] Таймаут: %1").arg(desc));
    emit playbackFailed("TIMEOUT", QString("%1 превысила время ожидания ответа от %2")
                        .arg(desc, m_activePlugin->displayName()));
}
