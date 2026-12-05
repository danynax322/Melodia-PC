#pragma once

#include <QObject>
#include <QProcess>
#include <QNetworkAccessManager>
#include <QTimer>
#include <functional>
#include <memory>

class SpotifySoloistSession final : public QObject {
    Q_OBJECT

public:
    explicit SpotifySoloistSession(QObject* parent = nullptr);
    ~SpotifySoloistSession() override;

    QString dataDirectory() const { return m_dataDir; }
    void publishStatus();
    void restore();
    void connectWithKey(const QString& key);
    void removeKey();
    void setTransportAvailable(bool available);
    void setAuthorized(bool authorized);
    using Unpack = std::function<bool(const QByteArray&, const QString&)>;
    void installLatest(const QString& key, Unpack unpack);

signals:
    void statusChanged(const QString& message, bool hasKey, bool busy, bool authorized);
    void executableRequired(const QString& key);

public slots:
    void useExecutable(const QString& path);

private:
    struct Download;
    void fetchArchive(const std::shared_ptr<Download>& state);
    void installArchive(const Download& state);
    QString executable() const;
    QString keyPath() const;
    QString managedExecutable() const;
    void restartAfterFailure(int code);
    void startDaemon();
    void stopDaemon(std::function<void()> continuation);
    void finishSetup(bool ok);
    void setStatus(const QString& message);

    QString m_dataDir;
    QString m_cacheDir;
    QString m_status;
    QNetworkAccessManager m_network;
    QTimer m_startDeadline;
    QTimer m_retryTimer;
    int m_restarts = 0;
    bool m_expired = false;
    QProcess m_daemon;
    QProcess m_setup;
    QByteArray m_previousKey;
    int m_setupSequence = 0;
    bool m_setupInProgress = false;
    bool m_invalidKey = false;
    std::function<void()> m_afterStop;
    bool m_transport = false;
    bool m_authorized = false;
    bool m_busy = false;
};
