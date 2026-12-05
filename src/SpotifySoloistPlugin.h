#pragma once

#include "PlaybackPluginAPI.h"
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <functional>

class SpotifySoloistPlugin final : public IPlaybackPlugin {
    Q_OBJECT

public:
    using Exchange = std::function<QJsonObject(const QJsonArray&)>;
    explicit SpotifySoloistPlugin(Exchange exchange, QObject* parent = nullptr);

    QString pluginId() const override { return QStringLiteral("spotify_soloist"); }
    QString displayName() const override { return QStringLiteral("Spotify Soloist"); }
    QString serviceName() const override { return QStringLiteral("Spotify"); }

    void initialize(const QVariantMap&, uint64_t requestId) override;
    void shutdown() override;
    bool isAvailable() const override { return m_state.isConnected; }
    void connectPlugin(uint64_t requestId) override;
    void disconnectPlugin(uint64_t requestId) override;
    PlaybackCapabilities getCapabilities() const override { return m_state.capabilities; }
    PlaybackStateSnapshot getPlaybackState() const override { return m_state; }

    void play(const PlaybackTrackInfo& track, uint64_t requestId) override;
    void pause(uint64_t requestId) override;
    void resume(uint64_t requestId) override;
    void togglePlayPause(uint64_t requestId) override;
    void seek(uint64_t positionMs, uint64_t requestId) override;
    void skipNext(uint64_t requestId) override;
    void skipPrevious(uint64_t requestId) override;
    void cancelRequest(uint64_t requestId) override;
    void setVolumePercent(int percent);
    void adoptExternalPlayback();

signals:
    void volumeSynced(int percent);
    void transportAvailable(bool available);
    void authorizationChanged(bool authorized);
    void externalPlaybackAvailable();

private:
    void exchangeEvents();
    void handleEvent(const QJsonObject& event);
    void updatePlayback(const QJsonObject& event);
    void setConnected(bool connected);
    void send(const QString& command, QJsonObject fields = {});
    void control(const QString& command, uint64_t requestId, QJsonObject fields = {});
    void dispatchPendingPlay();
    void skip(const QString& command, uint64_t requestId);

    Exchange m_exchange;
    QTimer m_timer;
    QElapsedTimer m_requestedTrackBuffering;
    bool m_retriedBufferedPlay = false;
    QElapsedTimer m_pendingDeadline;
    QElapsedTimer m_snapshotRequest;
    QJsonArray m_commands;
    PlaybackStateSnapshot m_state;
    PlaybackStateSnapshot m_lastPlaying;
    PlaybackTrackInfo m_requestedTrack;
    QString m_pendingCommand;
    QString m_skipFromUri;
    QString m_managedTrackUri;
    QString m_supersededUri;
    qint64 m_latestPositionTimestamp = 0;
    uint64_t m_pendingPlay = 0;
    int m_volume = 80;
    bool m_selected = false;
    bool m_managesQueue = false;
    bool m_playDispatched = false;
    bool m_activationRequested = false;
    bool m_playAccepted = false;
    bool m_deviceActive = false;
    bool m_transportHealthy = true;
};
