#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QTimer>
#include <QSettings>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <algorithm>
#include <csignal>
#include <memory>

#include "MainWindow.h"
#include "AppTranslator.h"

namespace {
volatile std::sig_atomic_t exitRequested = 0;
void requestExit(int) { exitRequested = 1; }

bool stagePreviewResources(const QDir& source, const QDir& target) {
    for (const auto& directory : {"config", "cache", "data", "preferences", "assets/covers/cache"}) {
        if (!target.mkpath(directory)) return false;
    }
    const auto copyTree = [](const auto& copy, const QFileInfo& entry, const QString& destination) -> bool {
#ifndef Q_OS_WIN
        Q_UNUSED(copy);
        return QFile::link(entry.absoluteFilePath(), destination);
#else
        if (!entry.isDir()) return QFile::copy(entry.absoluteFilePath(), destination);
        if (!QDir().mkpath(destination)) return false;
        for (const auto& child : QDir(entry.absoluteFilePath()).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot)) {
            if (!copy(copy, child, QDir(destination).filePath(child.fileName()))) return false;
        }
        return true;
#endif
    };
    for (const auto& name : {"docs", "plugins", "python_services", "themes"}) {
        if (!copyTree(copyTree, QFileInfo(source.filePath(name)), target.filePath(name))) return false;
    }
    for (const auto& entry : QDir(source.filePath("assets")).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot)) {
        if (entry.fileName() == "covers") continue;
        if (!copyTree(copyTree, entry, target.filePath("assets/" + entry.fileName()))) return false;
    }
    return QFile::copy(source.filePath("config/settings.default.json"), target.filePath("config/settings.default.json"));
}

void configurePreview(const QDir& target) {
    for (const auto& name : {"XDG_CONFIG_HOME", "APPDATA"}) qputenv(name, target.filePath("config").toUtf8());
    for (const auto& name : {"XDG_DATA_HOME", "LOCALAPPDATA"}) qputenv(name, target.filePath("data").toUtf8());
    qputenv("XDG_CACHE_HOME", target.filePath("cache").toUtf8());
    qputenv("XDG_STATE_HOME", target.filePath("data").toUtf8());
    qputenv("NETRC", target.filePath("netrc").toUtf8());
    qputenv("MELODIA_SOLOIST_DATA_DIR", target.filePath("data/soloist").toUtf8());
    qunsetenv("SOLOIST_BIN");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, target.filePath("preferences"));
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, target.filePath("preferences"));
}
}

int main(int argc, char *argv[]) {
    const bool preview = std::any_of(argv + 1, argv + argc, [](const char* argument) {
        return QByteArray(argument) == "--preview-onboarding";
    });
    std::unique_ptr<QTemporaryDir> previewProfile;
    if (preview) {
        previewProfile = std::make_unique<QTemporaryDir>();
        if (!previewProfile->isValid()) {
            qCritical("Cannot create the temporary Melodia profile.");
            return 1;
        }
        configurePreview(QDir(previewProfile->path()));
    }

    QApplication app(argc, argv);
    app.setProperty("previewOnboarding", preview);
    const auto appDirPath = QCoreApplication::applicationDirPath();
    if (preview && !stagePreviewResources(QDir(appDirPath), QDir(previewProfile->path()))) {
        qCritical("Cannot stage resources for the temporary Melodia profile.");
        return 1;
    }
#ifdef Q_OS_WIN
    PyConfig pythonConfig;
    PyConfig_InitPythonConfig(&pythonConfig);
    pythonConfig.parse_argv = 0;
    const auto bundledHome = QDir(appDirPath).filePath("python");
    if (QFileInfo::exists(QDir(bundledHome).filePath("Lib/os.py"))) {
        pythonConfig.use_environment = 0;
        pythonConfig.user_site_directory = 0;
        const auto home = QDir::toNativeSeparators(bundledHome).toStdWString();
        const auto result = PyConfig_SetString(&pythonConfig, &pythonConfig.home, home.c_str());
        if (PyStatus_Exception(result)) {
            PyConfig_Clear(&pythonConfig);
            qCritical("Cannot configure the bundled Python runtime.");
            return 1;
        }
    }
    py::scoped_interpreter guard(&pythonConfig);
#else
    py::scoped_interpreter guard{};
#endif

    if (preview) py::module_::import("sys").attr("dont_write_bytecode") = true;
    const QString runtimeDir = preview ? previewProfile->path()
                                       : qEnvironmentVariable("MELODIA_RUNTIME_DIR", appDirPath);
    if (!QDir::setCurrent(runtimeDir)) {
        qCritical("Cannot open Melodia runtime directory: %s", qUtf8Printable(runtimeDir));
        return 1;
    }

    const auto leavePreviewDirectory = qScopeGuard([&] {
        if (preview) QDir::setCurrent(appDirPath);
    });

    app.setApplicationName("Melodia");
    app.setApplicationDisplayName("Melodia (Мелодия)");
    AppTranslator translations;
    app.installTranslator(&translations);
    app.setApplicationVersion("1.0.0");
    app.setWindowIcon(QIcon("assets/app_icon.ico"));
    QApplication::setEffectEnabled(Qt::UI_FadeMenu, true);

    if (QScreen* primary = app.primaryScreen()) {
        const QRect fullGeom = primary->geometry();
        const QRect availGeom = primary->availableGeometry();
        qInfo("[StartupDisplay] Screen='%s' full=%dx%d avail=%dx%d dpr=%.2f logicalDpi=%.1f",
              qUtf8Printable(primary->name()),
              fullGeom.width(), fullGeom.height(),
              availGeom.width(), availGeom.height(),
              primary->devicePixelRatio(), primary->logicalDotsPerInch());
    }

    bool startMinimized = !preview && app.arguments().contains("--minimized", Qt::CaseInsensitive);

    MainWindow window(startMinimized);
    if (!startMinimized && !window.launchesOnboarding()) {
        window.show();
    } else if (startMinimized && !window.shouldStartHiddenInTray()) {
        window.showMinimized();
    }

    std::signal(SIGTERM, requestExit);
    std::signal(SIGINT, requestExit);
    QTimer signalTimer;
    QObject::connect(&signalTimer, &QTimer::timeout, &app, [&app] {
        if (exitRequested) app.exit(0);
    });
    signalTimer.start(100);
    int result;
    {
        py::gil_scoped_release release;
        result = app.exec();
    }
    return result;
}
