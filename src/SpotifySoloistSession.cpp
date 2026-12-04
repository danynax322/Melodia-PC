#include "SpotifySoloistSession.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTimer>
#include <QTemporaryDir>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QDate>
#include <utility>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
QString executableName() {
#ifdef Q_OS_WIN
    return QStringLiteral("soloist.exe");
#else
    return QStringLiteral("soloist");
#endif
}

QProcessEnvironment soloistEnvironment() {
    auto env = QProcessEnvironment::systemEnvironment();
    if (env.contains("MELODIA_APPIMAGE_RUNTIME")) {
        const auto oldLibraries = env.value("MELODIA_HOST_LIBRARY_PATH");
        if (oldLibraries.isEmpty()) env.remove("LD_LIBRARY_PATH");
        else env.insert("LD_LIBRARY_PATH", oldLibraries);
    }
    env.remove("PYTHONHOME");
    env.remove("PYTHONPATH");
    return env;
}

bool makePrivateDirectory(const QString& path) {
    if (!QDir().mkpath(path)) return false;
#ifdef Q_OS_WIN
    return true; // Use the ACL inherited from the current user's local profile.
#else
    return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
}
}

SpotifySoloistSession::SpotifySoloistSession(QObject* parent) : QObject(parent) {
#ifdef Q_OS_WIN
    const auto dataRoot = qEnvironmentVariable("LOCALAPPDATA", QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    const auto cacheRoot = dataRoot;
#else
    const auto dataRoot = qEnvironmentVariable("XDG_DATA_HOME", QDir::home().filePath(".local/share"));
    const auto cacheRoot = qEnvironmentVariable("XDG_CACHE_HOME", QDir::home().filePath(".cache"));
#endif
    m_dataDir = QDir(qEnvironmentVariable("MELODIA_SOLOIST_DATA_DIR",
                                         QDir(dataRoot).filePath("melodia/soloist"))).absolutePath();
    m_cacheDir = QDir(cacheRoot).filePath("melodia/soloist");
    m_status = QFile::exists(keyPath()) ? tr("Ключ сохранён") : tr("Spotify не подключён");

    for (auto* process : {&m_daemon, &m_setup}) {
#ifdef Q_OS_WIN
        process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
            args->flags |= CREATE_NO_WINDOW;
        });
#endif
        process->setStandardOutputFile(QProcess::nullDevice());
        if (process != &m_daemon) process->setStandardErrorFile(QProcess::nullDevice());
    }
    m_daemon.setProcessEnvironment(soloistEnvironment());
    m_setup.setProcessEnvironment(soloistEnvironment());
    m_startDeadline.setSingleShot(true);
    m_retryTimer.setSingleShot(true);
    connect(&m_retryTimer, &QTimer::timeout, this, &SpotifySoloistSession::startDaemon);
    connect(&m_startDeadline, &QTimer::timeout, this, [this] {
        if (!m_transport && m_daemon.state() != QProcess::NotRunning) m_daemon.kill();
    });
    connect(&m_daemon, &QProcess::readyReadStandardError, this, [this] {
        auto diagnostic = m_daemon.readAllStandardError().toLower();
        m_invalidKey |= diagnostic.contains("cannot read stored api key");
        diagnostic.fill('\0');
    });
    connect(&m_setup, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
        finishSetup(code == 0 && exit == QProcess::NormalExit);
    });
    connect(&m_setup, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finishSetup(false);
    });
    connect(&m_daemon, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        m_startDeadline.stop();
        auto diagnostic = m_daemon.readAllStandardError().toLower();
        m_invalidKey |= diagnostic.contains("cannot read stored api key");
        diagnostic.fill('\0');
        m_transport = false;
        m_authorized = false;
        if (m_afterStop) {
            auto continuation = std::exchange(m_afterStop, {});
            continuation();
        } else {
            restartAfterFailure(code);
        }
    });
    connect(&m_daemon, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        m_busy = false;
        m_startDeadline.stop();
        setStatus(tr("Не удалось запустить Spotify Soloist. Проверьте установку."));
    });
}

SpotifySoloistSession::~SpotifySoloistSession() {
    for (auto* process : {&m_setup, &m_daemon}) {
        if (process->state() == QProcess::NotRunning) continue;
        process->disconnect(this);
        process->terminate();
        if (!process->waitForFinished(700)) {
            process->kill();
            process->waitForFinished(700);
        }
    }
}

QString SpotifySoloistSession::keyPath() const {
    return QDir(m_dataDir).filePath("credentials/api_key");
}

QString SpotifySoloistSession::managedExecutable() const {
    return QDir(m_dataDir).filePath("program/" + executableName());
}

QString SpotifySoloistSession::executable() const {
    const auto name = executableName();
    const QDir application(QCoreApplication::applicationDirPath());
    for (const auto& candidate : {qEnvironmentVariable("SOLOIST_BIN"), managedExecutable(),
                                  QSettings("Melodia", "Melodia").value("soloist/executable").toString(),
                                  application.filePath(name), application.filePath("../soloist/" + name),
                                  QStandardPaths::findExecutable(name)}) {
        const QFileInfo file(candidate);
        if (file.isFile() && file.isExecutable()) return file.absoluteFilePath();
    }
    return {};
}

void SpotifySoloistSession::useExecutable(const QString& path) {
    if (QFileInfo(path).isExecutable() && QFileInfo(path).isFile()) {
        QSettings("Melodia", "Melodia").setValue("soloist/executable", path);
        setStatus(tr("Soloist найден. Нажмите «Подключить»."));
    }
}

void SpotifySoloistSession::publishStatus() {
    emit statusChanged(m_status, QFile::exists(keyPath()), m_busy, m_authorized);
}

void SpotifySoloistSession::setStatus(const QString& message) {
    m_status = message;
    publishStatus();
}

void SpotifySoloistSession::restore() {
    if (!QFile::exists(keyPath()) || m_transport || m_busy) return;
    if (executable().isEmpty()) {
        setStatus(tr("Spotify Soloist требуется установить."));
        emit executableRequired({});
        return;
    }
    startDaemon();
}

void SpotifySoloistSession::connectWithKey(const QString& key) {
    if (m_busy) return;
    m_restarts = 0;
    if (key.isEmpty() && m_transport) return;
    const auto binary = executable();
    if (binary.isEmpty() || m_expired) {
        setStatus(tr("Требуется установка актуальной версии Spotify Soloist."));
        emit executableRequired(key);
        return;
    }
    if (key.isEmpty()) {
        if (QFile::exists(keyPath())) startDaemon();
        else setStatus(tr("Введите персональный API-ключ Spotify Soloist."));
        return;
    }
    if (key.size() > 1024 || key.contains(QChar::Null) || key.contains('\n') || key.contains('\r')) {
        setStatus(tr("Введите ключ одной строкой."));
        return;
    }
    if (m_transport && m_daemon.state() == QProcess::NotRunning) {
        setStatus(tr("Закройте отдельно запущенный Soloist перед заменой ключа."));
        return;
    }

    const auto credentialsDirectory = QFileInfo(keyPath()).absolutePath();
    if (!makePrivateDirectory(m_dataDir) || !makePrivateDirectory(credentialsDirectory)) {
        setStatus(tr("Не удалось открыть каталог ключа Spotify Soloist."));
        return;
    }
    QFile previous(keyPath());
    if (previous.exists()) {
        if (!previous.open(QIODevice::ReadOnly)) {
            setStatus(tr("Не удалось прочитать предыдущий ключ Spotify Soloist."));
            return;
        }
        m_previousKey = previous.readAll();
        previous.close();
    }

    m_busy = true;
    m_setupInProgress = true;
    setStatus(tr("Сохраняем ключ…"));
    const int sequence = ++m_setupSequence;
    stopDaemon([this, binary, input = key.toUtf8() + '\n', sequence]() mutable {
        // Soloist binds its stored key to the data directory used by this command.
        m_setup.start(binary, {"setup-api-key", "--data-dir", m_dataDir});
        m_setup.write(input);
        input.fill('\0');
        m_setup.closeWriteChannel();
        QTimer::singleShot(10000, &m_setup, [this, sequence] {
            if (m_setupInProgress && sequence == m_setupSequence) m_setup.kill();
        });
    });
}

void SpotifySoloistSession::finishSetup(bool ok) {
    if (!m_setupInProgress) return;
    m_setupInProgress = false;
    const QString file = keyPath();
    ok = ok && QFileInfo(file).isFile() && QFileInfo(file).size() > 0;
#ifndef Q_OS_WIN
    if (ok) ok = QFile::setPermissions(file, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    if (!ok) {
        if (m_previousKey.isEmpty()) {
            QFile::remove(file);
        } else {
            QSaveFile previous(file);
            if (previous.open(QIODevice::WriteOnly)) {
                previous.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
                if (previous.write(m_previousKey) == m_previousKey.size()) previous.commit();
            }
        }
    }
    const bool hadPreviousKey = !m_previousKey.isEmpty();
    m_previousKey.fill('\0');
    m_previousKey.clear();
    if (!ok) {
        m_busy = false;
        setStatus(tr("Soloist не сохранил ключ. Проверьте ключ и версию программы."));
        if (hadPreviousKey) {
            const int sequence = m_setupSequence;
            QTimer::singleShot(750, this, [this, sequence] {
                if (!m_busy && m_setupSequence == sequence && QFile::exists(keyPath())) startDaemon();
            });
        }
        return;
    }
    m_invalidKey = false;
    startDaemon();
}

void SpotifySoloistSession::startDaemon() {
    if (m_daemon.state() != QProcess::NotRunning || m_transport) return;
    const auto binary = executable();
    if (binary.isEmpty() || !makePrivateDirectory(m_dataDir) || !makePrivateDirectory(m_cacheDir)) {
        m_busy = false;
        setStatus(tr("Проверьте установку Spotify Soloist и каталог его данных."));
        return;
    }
    m_busy = true;
    m_invalidKey = false;
    setStatus(tr("Запускаем Spotify Soloist…"));
    m_daemon.start(binary, {"--device-name", "Melodia (Soloist)", "--data-dir", m_dataDir,
                            "--cache-dir", m_cacheDir, "--cache-size", "256", "--ws", "127.0.0.1:0"});
    m_startDeadline.start(25000);
}

void SpotifySoloistSession::restartAfterFailure(int code) {
    m_busy = false;
    if (m_invalidKey) {
        setStatus(tr("Spotify Soloist не может прочитать сохранённый ключ. Введите ключ заново в настройках."));
    } else if (code == 10) {
        m_expired = true;
        setStatus(tr("Версия Spotify Soloist устарела. Нажмите «Подключить», чтобы обновить её."));
    } else if (QFile::exists(keyPath()) && m_restarts < 3) {
        setStatus(tr("Spotify Soloist завершился с кодом %1. Восстанавливаем соединение…").arg(code));
        m_retryTimer.start(1000 * (1 << m_restarts++));
    } else {
        setStatus(tr("Spotify Soloist остановлен (код %1). Нажмите «Подключить» для повторного запуска.").arg(code));
    }
}

struct SpotifySoloistSession::Download {
    QUrl url;
    QString key;
    Unpack unpack;
    QByteArray bytes;
    QByteArray etag;
    qint64 total = 0;
    int attempts = 0;
};

void SpotifySoloistSession::installLatest(const QString& key, Unpack unpack) {
    if (m_busy) return;
    const auto architecture = QSysInfo::buildCpuArchitecture();
    QString archive;
#ifdef Q_OS_WIN
    if (architecture == "x86_64") archive = "soloist_release_windows_x86_64.zip";
#elif defined(Q_OS_LINUX)
    if (architecture == "x86_64") archive = "soloist_release_x86_64.tar.gz";
    else if (architecture == "arm64") archive = "soloist_release_arm64.tar.gz";
#endif
    if (archive.isEmpty()) {
        setStatus(tr("Spotify Soloist недоступен для этой сборки Melodia."));
        return;
    }
    const QUrl url("https://soloist-builds.spotifycdn.com/" + archive);
    m_busy = true;
    setStatus(tr("Загружаем Spotify Soloist с сервера Spotify…"));
    auto state = std::make_shared<Download>();
    state->url = url;
    state->key = key;
    state->unpack = std::move(unpack);
    fetchArchive(state);
}

void SpotifySoloistSession::fetchArchive(const std::shared_ptr<Download>& state) {
    constexpr qint64 limit = 80 * 1024 * 1024;
    constexpr qint64 partSize = 1024 * 1024;
    const auto offset = state->bytes.size();
    QNetworkRequest request(state->url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setTransferTimeout(15000);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setRawHeader("Range", QByteArray("bytes=") + QByteArray::number(offset) + '-' +
                         QByteArray::number(offset + partSize - 1));
    if (!state->etag.isEmpty()) request.setRawHeader("If-Range", state->etag);
    auto* reply = m_network.get(request);
    auto part = std::make_shared<QByteArray>();
    const auto collect = [reply, part] {
        if (reply->bytesAvailable() > limit - part->size()) {
            reply->abort();
            return;
        }
        *part += reply->readAll();
    };
    connect(reply, &QNetworkReply::readyRead, this, collect);
    connect(reply, &QNetworkReply::finished, this, [this, state, reply, offset, part, collect] {
        const auto error = reply->error();
        if (error == QNetworkReply::NoError) collect();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto range = QString::fromLatin1(reply->rawHeader("Content-Range"));
        const auto etag = reply->rawHeader("ETag");
        reply->deleteLater();
        if (error == QNetworkReply::NoError && status == 200 && offset == 0 && !part->isEmpty()) {
            state->bytes = std::move(*part);
            installArchive(*state);
            return;
        }
        const auto bounds = QRegularExpression(QStringLiteral(R"(^bytes (\d+)-(\d+)/(\d+)$)")).match(range);
        const auto last = bounds.captured(2).toLongLong();
        const auto total = bounds.captured(3).toLongLong();
        const bool validPart = error == QNetworkReply::NoError && status == 206 &&
            bounds.hasMatch() && bounds.captured(1).toLongLong() == offset &&
            last >= offset && last < total && part->size() == last - offset + 1 &&
            total <= limit && (state->total == 0 || state->total == total) &&
            (state->etag.isEmpty() || state->etag == etag);
        if (validPart) {
            state->total = total;
            if (!etag.startsWith("W/")) state->etag = etag;
            state->bytes += *part;
            state->attempts = 0;
            setStatus(tr("Загрузка Spotify Soloist — %1%").arg(state->bytes.size() * 100 / total));
            if (state->bytes.size() == total) {
                installArchive(*state);
                return;
            }
        } else if (++state->attempts >= 3) {
            m_busy = false;
            setStatus(tr("Не удалось загрузить Spotify Soloist (код сети %1).").arg(int(error)));
            return;
        }
        QTimer::singleShot(validPart ? 0 : 800, this, [this, state] { fetchArchive(state); });
    });
}

void SpotifySoloistSession::installArchive(const Download& state) {
    m_busy = false;
    QTemporaryDir staging;
    const auto staged = QDir(staging.path()).filePath(executableName());
    if (!staging.isValid() || !state.unpack(state.bytes, staged)) {
        setStatus(tr("Не удалось извлечь исполняемый файл из архива Spotify."));
        return;
    }
    QProcess probe;
#ifdef Q_OS_WIN
    probe.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#endif
    probe.setProcessEnvironment(soloistEnvironment());
    probe.start(staged, {"--version"});
    const bool finished = probe.waitForFinished(2500);
    const auto version = QString::fromUtf8(probe.readAllStandardOutput()).trimmed();
    const auto match = QRegularExpression(R"(^soloist (\d+\.\d+\.\d+\.\d+) build \d+ \((\d{8})\))").match(version);
    const auto built = QDate::fromString(match.captured(2), "yyyyMMdd");
    if (!finished || probe.exitStatus() != QProcess::NormalExit || probe.exitCode() != 0 ||
        !built.isValid() || built.daysTo(QDate::currentDate()) >= 90) {
        if (!finished) { probe.kill(); probe.waitForFinished(500); }
        setStatus(tr("Spotify предоставил неподдерживаемую или устаревшую версию Soloist."));
        return;
    }

    const auto target = managedExecutable();
    QFile source(staged);
    QSaveFile installed(target);
    if (!makePrivateDirectory(QFileInfo(target).absolutePath()) || !source.open(QIODevice::ReadOnly) ||
        !installed.open(QIODevice::WriteOnly)) {
        setStatus(tr("Не удалось сохранить Spotify Soloist."));
        return;
    }
    const auto data = source.readAll();
#ifndef Q_OS_WIN
    installed.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
    if (installed.write(data) != data.size() || !installed.commit()) {
        setStatus(tr("Не удалось сохранить Spotify Soloist."));
        return;
    }
    m_expired = false;
    if (!state.key.isEmpty() || QFile::exists(keyPath())) connectWithKey(state.key);
    else setStatus(tr("Spotify Soloist установлен. Введите персональный ключ."));
}

void SpotifySoloistSession::stopDaemon(std::function<void()> continuation) {
    m_startDeadline.stop();
    m_retryTimer.stop();
    if (m_daemon.state() == QProcess::NotRunning) {
        continuation();
        return;
    }
    m_afterStop = std::move(continuation);
    const auto processId = m_daemon.processId();
    m_daemon.terminate();
    QTimer::singleShot(2000, &m_daemon, [this, processId] {
        if (m_afterStop && m_daemon.processId() == processId) m_daemon.kill();
    });
}

void SpotifySoloistSession::removeKey() {
    if (m_busy) return;
    if (m_transport && m_daemon.state() == QProcess::NotRunning) {
        setStatus(tr("Закройте отдельно запущенный Soloist перед удалением ключа."));
        return;
    }
    m_busy = true;
    publishStatus();
    stopDaemon([this] {
        m_busy = false;
        m_authorized = false;
        const QString path = keyPath();
        setStatus((!QFile::exists(path) || QFile::remove(path)) ? tr("Ключ удалён")
                                                               : tr("Не удалось удалить ключ."));
    });
}

void SpotifySoloistSession::setTransportAvailable(bool available) {
    m_transport = available;
    if (available) m_startDeadline.stop();
    if (!available) {
        m_authorized = false;
        if (m_daemon.state() == QProcess::Running && !m_afterStop) m_startDeadline.start(15000);
        if (!m_busy && !m_retryTimer.isActive() && !m_expired)
            setStatus(tr("Связь с Spotify Soloist прервана."));
    }
}

void SpotifySoloistSession::setAuthorized(bool authorized) {
    if (m_setupInProgress || m_afterStop) return;
    m_authorized = authorized;
    if (authorized) {
        QTimer::singleShot(30000, this, [this] { if (m_authorized) m_restarts = 0; });
    }
    m_busy = false;
    setStatus(authorized ? tr("Spotify подключён")
                         : tr("В приложении Spotify выберите устройство «Melodia (Soloist)»."));
}
