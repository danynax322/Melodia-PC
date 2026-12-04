#include "SpotifySoloistSession.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

class SoloistSessionTest : public QObject {
    Q_OBJECT

private slots:
    void savesReplacesAndRemovesKey();
    void installsOfficialArchive();
};

void SoloistSessionTest::savesReplacesAndRemovesKey() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("MELODIA_SOLOIST_DATA_DIR", directory.path().toUtf8());
    qputenv("SOLOIST_BIN", QCoreApplication::applicationFilePath().toUtf8());

    const QString keyPath = QDir(directory.path()).filePath("credentials/api_key");
    const auto savedKey = [&]() {
        QFile key(keyPath);
        return key.open(QIODevice::ReadOnly) ? key.readAll() : QByteArray();
    };
    SpotifySoloistSession session;
    bool saved = false;
    bool busy = false;
    bool authorized = false;
    connect(&session, &SpotifySoloistSession::statusChanged, this,
            [&](const QString&, bool hasKey, bool isBusy, bool isAuthorized) {
        saved = hasKey;
        busy = isBusy;
        authorized = isAuthorized;
    });
    session.connectWithKey("first-test-key");
    QTRY_COMPARE(savedKey(), QByteArray("first-test-key"));
    QVERIFY(saved);
    session.setTransportAvailable(true);
    session.setAuthorized(true);
    QVERIFY(authorized);
    QVERIFY(!busy);

    session.connectWithKey("reject-test-key");
    QTRY_VERIFY(!busy);
    QCOMPARE(savedKey(), QByteArray("first-test-key"));

    session.connectWithKey("replacement-test-key");
    QTRY_COMPARE(savedKey(), QByteArray("replacement-test-key"));
    session.setTransportAvailable(true);
    session.setAuthorized(true);
    session.removeKey();
    QTRY_VERIFY(!QFile::exists(keyPath));
    QVERIFY(!authorized);
    QVERIFY(!saved);
}

void SoloistSessionTest::installsOfficialArchive() {
    if (!qEnvironmentVariableIsSet("MELODIA_TEST_DOWNLOAD_SOLOIST")) QSKIP("Opt-in live Spotify CDN check");

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    qputenv("MELODIA_SOLOIST_DATA_DIR", directory.filePath("data").toUtf8());
    qunsetenv("SOLOIST_BIN");
    SpotifySoloistSession session;
    bool complete = false;
    QString status;
    connect(&session, &SpotifySoloistSession::statusChanged, this,
            [&](const QString& message, bool, bool busy, bool) { status = message; complete = !busy; });

#ifdef Q_OS_WIN
    const auto executable = directory.filePath("data/program/soloist.exe");
    const auto archive = directory.filePath("soloist.zip");
    const auto windows = QStringLiteral("True");
#else
    const auto executable = directory.filePath("data/program/soloist");
    const auto archive = directory.filePath("soloist.tar.gz");
    const auto windows = QStringLiteral("False");
#endif
    session.installLatest({}, [&](const QByteArray& data, const QString& fileName) {
        QFile file(archive);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) return false;
        file.close();
        const auto extract = QStringLiteral(
            "from pathlib import Path; import sys; import soloist_install;"
            "soloist_install.extract_executable(Path(sys.argv[1]).read_bytes(), sys.argv[2], %1)").arg(windows);
        return QProcess::execute(qEnvironmentVariable("MELODIA_TEST_PYTHON", "python3"),
                                 {"-c", extract, archive, fileName}) == 0;
    });
    QTRY_VERIFY_WITH_TIMEOUT(complete, 360000);
    QVERIFY2(QFileInfo(executable).isExecutable(), qPrintable(status));
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto arguments = app.arguments();
    if (arguments.value(1) == "setup-api-key") {
        if (arguments.size() != 4 || arguments.at(2) != "--data-dir") return 2;
        QFile in;
        if (!in.open(stdin, QIODevice::ReadOnly)) return 3;
        const auto key = in.readLine().trimmed();
        const QDir directory(arguments.at(3));
        if (directory.absolutePath() != qEnvironmentVariable("MELODIA_SOLOIST_DATA_DIR")) return 4;
        if (!directory.mkpath("credentials")) return 5;
        QFile file(directory.filePath("credentials/api_key"));
        if (!file.open(QIODevice::WriteOnly) || file.write(key) != key.size()) return 6;
        return key == "reject-test-key" ? 7 : 0;
    }
    if (arguments.value(1) == "--device-name") {
        QTimer::singleShot(30000, &app, &QCoreApplication::quit);
        return app.exec();
    }
    SoloistSessionTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_spotify_soloist_session.moc"
