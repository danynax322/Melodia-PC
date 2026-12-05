#pragma once

#include "PlaybackPluginAPI.h"
#include <QTimer>
#include <atomic>

class MockPlaybackPlugin : public IPlaybackPlugin {
    Q_OBJECT

public:
    explicit MockPlaybackPlugin(QObject* parent = nullptr);
    ~MockPlaybackPlugin() override;

    QString pluginId() const override { return "mock_playback"; }
    QString displayName() const override { return "Mock Playback Plugin (Тестовый стенд)"; }
    QString serviceName() const override { return "MockSpotify"; }

    void initialize(const QVariantMap& config, uint64_t requestId) override;
    void shutdown() override;
    bool isAvailable() const override { return m_available; }
    void connectPlugin(uint64_t requestId) override;
    void disconnectPlugin(uint64_t requestId) override;
    PlaybackCapabilities getCapabilities() const override { return m_caps; }

    void play(const PlaybackTrackInfo& track, uint64_t requestId) override;
    void pause(uint64_t requestId) override;
    void resume(uint64_t requestId) override;
    void togglePlayPause(uint64_t requestId) override;
    void seek(uint64_t positionMs, uint64_t requestId) override;
    void skipNext(uint64_t requestId) override;
    void skipPrevious(uint64_t requestId) override;
    PlaybackStateSnapshot getPlaybackState() const override;
    void cancelRequest(uint64_t requestId) override;

    void setSimulatedCapabilities(const PlaybackCapabilities& caps);
    void simulateExternalTrackChange(const PlaybackTrackInfo& externalTrack);
    void simulateError(const QString& code, const QString& message);
    void simulateDisconnect(const QString& reason);

private slots:
    void onProgressTick();

private:
    bool m_available = true;
    bool m_connected = false;
    bool m_isPlaying = false;
    uint64_t m_positionMs = 0;
    uint64_t m_durationMs = 0;
    int m_latencyMs = 120;
    std::atomic<uint64_t> m_latestRequestId{0};

    PlaybackTrackInfo m_currentTrack;
    PlaybackCapabilities m_caps;
    QTimer* m_tickTimer = nullptr;
};
