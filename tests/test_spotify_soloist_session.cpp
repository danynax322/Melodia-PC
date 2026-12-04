#include "SpotifySoloistSession.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

class SoloistSessionTest : public QObject {
    Q_OBJECT

private slots:
    void savesReplacesAndRemovesKey();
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
