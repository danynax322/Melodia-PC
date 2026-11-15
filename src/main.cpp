#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <QApplication>
#include <QIcon>
#include <QStringList>

#pragma push_macro("slots")
#undef slots
#include <pybind11/embed.h>
#pragma pop_macro("slots")

#include "MainWindow.h"

namespace py = pybind11;

int main(int argc, char *argv[]) {
    py::scoped_interpreter guard{};

    QApplication app(argc, argv);
    app.setApplicationName("Melodia");
    app.setApplicationDisplayName("Melodia (Мелодия)");
    app.setApplicationVersion("3.1.0");
    app.setWindowIcon(QIcon("assets/app_icon.ico"));

    bool startMinimized = app.arguments().contains("--minimized", Qt::CaseInsensitive);

    MainWindow window(startMinimized);
    if (!startMinimized) {
        window.show();
    } else if (!window.shouldStartHiddenInTray()) {
        window.showMinimized();
    }

    py::gil_scoped_release release;
    return app.exec();
}
