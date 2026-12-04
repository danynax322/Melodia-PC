#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <QObject>
#include <QString>
#include <QVariantMap>
#include <QRegularExpression>
#include <cstdint>
#include "TrackRowWidget.h"

struct PlaybackTrackInfo {
    QString trackId;
    QString spotifyUri;
    QString title;
    QString artist;
    QString album;
    QString url;
    QString service;
    QString coverUrl;
    QString coverPath;
    uint64_t durationMs = 0;
    QString albumId;

    static QString extractCleanSpotifyId(const QString& rawId, const QString& rawUrl) {
        QString candidate = rawId.trimmed();
        if (candidate.startsWith("sp_")) {
            candidate = candidate.mid(3);
        } else if (candidate.startsWith("spotify:track:")) {
            candidate = candidate.mid(QString("spotify:track:").length());
        }

        static const QRegularExpression idRegex("^[A-Za-z0-9]{22}$");
        if (idRegex.match(candidate).hasMatch()) {
            return candidate;
        }

        static const QRegularExpression uriRegex("spotify:track:([A-Za-z0-9]{22})");
        auto mUri = uriRegex.match(rawUrl);
        if (mUri.hasMatch()) {
            return mUri.captured(1);
        }

        static const QRegularExpression urlRegex("open\\.spotify\\.com/(?:intl-[a-zA-Z-]+/)?track/([A-Za-z0-9]{22})");
        auto mUrl = urlRegex.match(rawUrl);
        if (mUrl.hasMatch()) {
            return mUrl.captured(1);
        }

        return QString();
    }

    static PlaybackTrackInfo fromTrackItemData(const TrackItemData& t) {
        PlaybackTrackInfo info;
        info.title = t.title;
        info.artist = t.artist;
        info.album = t.albumName;
        info.albumId = t.albumId;
        info.url = t.url;
        info.service = t.service;
        info.coverUrl = t.coverUrl;
        info.coverPath = t.coverPath;
        info.durationMs = t.durationMs;

        QString cleanSpId = extractCleanSpotifyId({}, t.spotifyUri);
        if (cleanSpId.isEmpty()) cleanSpId = extractCleanSpotifyId(t.trackId, t.url);
        if (!cleanSpId.isEmpty()) {
            info.trackId = cleanSpId;
            info.spotifyUri = QString("spotify:track:%1").arg(cleanSpId);
        } else {
            info.trackId = t.trackId;
            info.spotifyUri = t.url.startsWith("spotify:track:") ? t.url : QString();
        }
        return info;
    }
};

struct PlaybackCapabilities {
    bool canPlay = false;
    bool canPause = false;
    bool canSeek = false;
    bool canSkipNext = false;
    bool canSkipPrevious = false;
    bool canReadPosition = false;
    bool canReadMetadata = false;
    bool canReadLibrary = false;

    bool operator==(const PlaybackCapabilities& other) const {
        return canPlay == other.canPlay &&
               canPause == other.canPause &&
               canSeek == other.canSeek &&
               canSkipNext == other.canSkipNext &&
               canSkipPrevious == other.canSkipPrevious &&
               canReadPosition == other.canReadPosition &&
               canReadMetadata == other.canReadMetadata &&
               canReadLibrary == other.canReadLibrary;
    }

    bool operator!=(const PlaybackCapabilities& other) const {
        return !(*this == other);
    }
};

enum class PluginPlaybackStatus {
    Disconnected = 0,
    Idle = 1,
    Connecting = 2,
    Buffering = 3,
    Playing = 4,
    Paused = 5,
    Stopped = 6,
    Advertisement = 7,
    Error = 8
};

struct PlaybackStateSnapshot {
    PluginPlaybackStatus status = PluginPlaybackStatus::Disconnected;
    bool isConnected = false;
    bool isPlaying = false;
    bool isAdvertisement = false;
    uint64_t positionMs = 0;
    uint64_t durationMs = 0;
    PlaybackTrackInfo currentTrack;
    PlaybackCapabilities capabilities;
    QString statusDetail;
};

class IPlaybackPlugin : public QObject {
    Q_OBJECT

public:
    explicit IPlaybackPlugin(QObject* parent = nullptr) : QObject(parent) {}
    ~IPlaybackPlugin() override = default;

    virtual QString pluginId() const = 0;
    virtual QString displayName() const = 0;
    virtual QString serviceName() const = 0;

    // Универсальный асинхронный контракт (не блокирует GUI-поток Qt)
    virtual void initialize(const QVariantMap& config, uint64_t requestId) = 0;
    virtual void shutdown() = 0;
    virtual bool isAvailable() const = 0;
    virtual void connectPlugin(uint64_t requestId) = 0;
    virtual void disconnectPlugin(uint64_t requestId) = 0;
    virtual PlaybackCapabilities getCapabilities() const = 0;

    virtual void play(const PlaybackTrackInfo& track, uint64_t requestId) = 0;
    virtual void pause(uint64_t requestId) = 0;
    virtual void resume(uint64_t requestId) = 0;
    virtual void togglePlayPause(uint64_t requestId) = 0;
    virtual void seek(uint64_t positionMs, uint64_t requestId) = 0;
    virtual void skipNext(uint64_t requestId) { Q_UNUSED(requestId); }
    virtual void skipPrevious(uint64_t requestId) { Q_UNUSED(requestId); }
    virtual PlaybackStateSnapshot getPlaybackState() const = 0;

    virtual void cancelRequest(uint64_t requestId) = 0;

signals:
    void pluginReady(const QString& pluginId, uint64_t requestId);
    void playbackStarted(const PlaybackTrackInfo& track, uint64_t requestId);
    void playbackPaused(uint64_t positionMs);
    void playbackStopped();
    void playbackPositionChanged(uint64_t positionMs, uint64_t durationMs);
    void trackChanged(const PlaybackTrackInfo& track);
    void playbackTrackMismatch(const PlaybackTrackInfo& actualTrack,
                               const PlaybackTrackInfo& requestedTrack,
                               uint64_t requestId);
    void playbackFailed(const QString& errorCode, const QString& reason, uint64_t requestId);
    void pluginDisconnected(const QString& reason);
    void capabilitiesChanged(const PlaybackCapabilities& caps);
    void debugLog(const QString& line);
};
