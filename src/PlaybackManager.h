#pragma once

#include "PlaybackPluginAPI.h"
#include <QMap>
#include <QTimer>
#include <atomic>

class PlaybackManager : public QObject {
    Q_OBJECT

public:
    explicit PlaybackManager(QObject* parent = nullptr);
    ~PlaybackManager() override;

    void registerPlugin(IPlaybackPlugin* plugin);
    bool selectActivePlugin(const QString& pluginId);
    void clearActivePlugin();

    IPlaybackPlugin* activePlugin() const { return m_activePlugin; }
    IPlaybackPlugin* pluginById(const QString& pluginId) const { return m_plugins.value(pluginId, nullptr); }
    QString activePluginId() const { return m_activePlugin ? m_activePlugin->pluginId() : QString(); }
    bool hasActivePlugin() const { return m_activePlugin != nullptr; }

    void initializeAll(const QVariantMap& defaultConfig = QVariantMap());
    void shutdownAll();

    uint64_t playTrack(const TrackItemData& track);
    void pause();
    void resume();
    void togglePlayPause();
    void seekToMs(uint64_t positionMs);
    void skipNext();
    void skipPrevious();
    void stop();

    PlaybackCapabilities activeCapabilities() const;
    PlaybackStateSnapshot activePlaybackState() const;

    bool isSeekTransitionPending() const;
    uint64_t pendingSeekTargetMs() const { return m_pendingSeekTargetMs; }

signals:
    void activePluginChanged(const QString& pluginId);
    void playbackStarted(const PlaybackTrackInfo& track);
    void playbackPaused(uint64_t positionMs);
    void playbackStopped();
    void playbackPositionChanged(uint64_t positionMs, uint64_t durationMs);
    void externalTrackChanged(const PlaybackTrackInfo& track);
    void playbackTrackMismatch(const PlaybackTrackInfo& actualTrack, const PlaybackTrackInfo& requestedTrack);
    void playbackFailed(const QString& errorCode, const QString& reason);
    void pluginDisconnected(const QString& reason);
    void capabilitiesChanged(const PlaybackCapabilities& caps);
    void debugLog(const QString& line);

private slots:
    void onCommandTimeout();

private:
    uint64_t nextRequestId();
    void armCommandTimeout(int timeoutMs, const QString& description);
    void disarmCommandTimeout();

    QMap<QString, IPlaybackPlugin*> m_plugins;
    IPlaybackPlugin* m_activePlugin = nullptr;

    std::atomic<uint64_t> m_requestCounter{100};
    uint64_t m_activePlayRequestId = 0;
    uint64_t m_activeSeekRequestId = 0;

    QTimer* m_commandTimeoutTimer = nullptr;
    QString m_pendingTimeoutDesc;

    qint64 m_seekLockUntilEpochMs = 0;
    uint64_t m_pendingSeekTargetMs = 0;
};
