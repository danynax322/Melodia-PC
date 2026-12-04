#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "SettingsDialog.h"
#include "UiMotion.h"
#include "MelodiaComboBox.h"
#include "ModalPanel.h"
#include "AvatarCrop.h"
#include "AppTranslator.h"
#include <QStyle>
#include <QAbstractItemView>

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QTabBar>
#include <QFileDialog>
#include <QColorDialog>
#include <QSettings>
#include <QFormLayout>
#include <QToolButton>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QUrl>
#include <QStandardPaths>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QShowEvent>
#include <QResizeEvent>
#include <QButtonGroup>
#include <QPainter>
#include <QPainterPath>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QGraphicsDropShadowEffect>
#include <QPropertyAnimation>
#include <QParallelAnimationGroup>
#include <QEasingCurve>

QPixmap SettingsDialog::createCircularAvatarPixmap(const QString& imagePath, int size, const QColor& borderColor) {
    QPixmap src;
    if (!imagePath.isEmpty() && QFile::exists(imagePath)) {
        src.load(imagePath);
    }
    QPixmap out(size, size);
    out.fill(Qt::transparent);

    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);

    QPainterPath clip;
    clip.addEllipse(2, 2, size - 4, size - 4);
    p.setClipPath(clip);

    if (!src.isNull()) {
        QPixmap scaled = src.scaled(size, size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        int x = (size - scaled.width()) / 2;
        int y = (size - scaled.height()) / 2;
        p.drawPixmap(x, y, scaled);
    } else {
        p.fillRect(0, 0, size, size, borderColor.darker(190));
        p.setPen(borderColor);
        QFont f = p.font();
        f.setPointSize(qMax(10, size / 3));
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRect(0, 0, size, size), Qt::AlignCenter, "♪");
    }

    p.setClipping(false);
    p.setPen(QPen(borderColor, 2.0));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(2, 2, size - 4, size - 4);
    return out;
}

#ifdef Q_OS_LINUX
static QString linuxAutostartPath() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
        .filePath("autostart/melodia.desktop");
}
#endif

bool SettingsDialog::isSystemAutoStartEnabled() {
    if (qApp->property("previewOnboarding").toBool()) return false;
#ifdef _WIN32
    QSettings reg("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", QSettings::NativeFormat);
    return reg.contains("Melodia") && !reg.value("Melodia").toString().trimmed().isEmpty();
#elif defined(Q_OS_LINUX)
    const auto path = linuxAutostartPath();
    if (!QFileInfo::exists(path)) return false;
    const QSettings entry(path, QSettings::IniFormat);
    return !entry.value("Desktop Entry/Hidden", false).toBool();
#else
    return false;
#endif
}

bool SettingsDialog::setSystemAutoStartEnabled(bool enabled) {
    if (qApp->property("previewOnboarding").toBool()) return false;
#ifdef _WIN32
    QSettings reg("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", QSettings::NativeFormat);
    if (enabled) {
        QString exePath = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        reg.setValue("Melodia", QString("\"%1\" --minimized").arg(exePath));
    } else {
        reg.remove("Melodia");
    }
    reg.sync();
    return reg.status() == QSettings::NoError;
#elif defined(Q_OS_LINUX)
    const auto path = linuxAutostartPath();
    if (!enabled) return !QFileInfo::exists(path) || QFile::remove(path);
    QString executable = qEnvironmentVariable("APPIMAGE");
    if (!QFileInfo(executable).isAbsolute() || !QFileInfo(executable).isExecutable()) {
        executable = QCoreApplication::applicationFilePath();
    }
    if (executable.contains('\n') || executable.contains('\r')) return false;
    QString execArgument;
    for (const QChar ch : executable) {
        if (ch == '%') execArgument += '%';
        if (ch == '\\' || ch == '"' || ch == '`' || ch == '$') execArgument += '\\';
        execArgument += ch;
    }
    execArgument.replace("\\", "\\\\");
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QSaveFile entry(path);
    if (!entry.open(QIODevice::WriteOnly)) return false;
    // Keep the command name independent of field-code escaping in the executable path.
    const auto data = QString("[Desktop Entry]\nType=Application\nName=Melodia\n"
                              "Exec=env \"%1\" --minimized\nTerminal=false\n")
        .arg(execArgument).toUtf8();
    return entry.write(data) == data.size() && entry.commit();
#else
    Q_UNUSED(enabled);
    return false;
#endif
}

SettingsDialog::SettingsDialog(
    AppSettings* settings,
    const QStringList& availableFonts,
    QWidget* parent,
    int initialTab
) : QWidget(parent), m_settings(settings) {
    if (m_settings->eqBandsDb.size() != 10) {
        m_settings->eqBandsDb = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    }

    m_appearanceDebounceTimer = new QTimer(this);
    m_appearanceDebounceTimer->setSingleShot(true);
    m_appearanceDebounceTimer->setInterval(35);
    connect(m_appearanceDebounceTimer, &QTimer::timeout, this, &SettingsDialog::appearanceChanged);

    m_windowOpacityDebounceTimer = new QTimer(this);
    m_windowOpacityDebounceTimer->setSingleShot(true);
    m_windowOpacityDebounceTimer->setInterval(38);
    connect(m_windowOpacityDebounceTimer, &QTimer::timeout, this, [this]() {
        emit windowOpacityChanged(m_settings->windowOpacity);
    });

    setupUi(availableFonts, initialTab);
}

void SettingsDialog::scheduleAppearanceUpdate() {
    if (m_appearanceDebounceTimer) {
        m_appearanceDebounceTimer->start();
    } else {
        emit appearanceChanged();
    }
}

void SettingsDialog::setCurrentTab(int index) {
    if (m_tabs && index >= 0 && index < m_tabs->count()) {
        m_tabs->setCurrentIndex(index);
        if (index == 4) populatePluginsContainer();
    }
}

void SettingsDialog::setupUi(const QStringList& availableFonts, int initialTab) {
    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);

    m_card = new QWidget(this);
    m_card->setObjectName("embeddedSettingsCard");

    auto* cardLayout = new QVBoxLayout(m_card);
    cardLayout->setContentsMargins(10, 4, 10, 6);
    cardLayout->setSpacing(10);

    m_tabs = new QTabWidget(m_card);
    m_tabs->setObjectName("settingsTabs");
    m_tabs->setUsesScrollButtons(true);
    if (m_tabs->tabBar()) {
        m_tabs->tabBar()->setUsesScrollButtons(true);
        m_tabs->tabBar()->setExpanding(false);
    }
    m_tabs->setMinimumSize(320, 160);

    m_tabs->addTab(createAppearanceTab(availableFonts), tr("Оформление"));
    m_tabs->addTab(createAudioEqTab(), tr("Эквалайзер"));
    m_tabs->addTab(createAccountsTab(), tr("Источники"));
    m_tabs->addTab(createIntegrationsTab(), tr("Профиль и облако"));
    m_tabs->addTab(createPluginsTab(), tr("Плагины"));
    m_tabs->addTab(createGeneralTab(), tr("Общие"));

    auto* workspace = new QHBoxLayout;
    workspace->setSpacing(18);
    m_categoryRail = new QWidget(m_card);
    m_categoryRail->setObjectName("settingsCategoryRail");
    auto* categories = new QVBoxLayout(m_categoryRail);
    categories->setContentsMargins(6, 8, 6, 8);
    categories->setSpacing(4);
    auto* group = new QButtonGroup(m_categoryRail);
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* button = new QPushButton(m_tabs->tabText(i), m_categoryRail);
        button->setObjectName("settingsCategory");
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        group->addButton(button, i);
        categories->addWidget(button);
    }
    categories->addStretch();
    m_categoryRail->setMinimumWidth(166);
    m_categoryRail->hide();
    workspace->addWidget(m_categoryRail);
    workspace->addWidget(m_tabs, 1);
    connect(group, &QButtonGroup::idClicked, m_tabs, &QTabWidget::setCurrentIndex);
    connect(m_tabs, &QTabWidget::currentChanged, group, [group](int index) {
        if (auto* button = group->button(index)) button->setChecked(true);
    });
    group->button(m_tabs->currentIndex())->setChecked(true);

    for (QSlider* slider : findChildren<QSlider*>()) {
        slider->installEventFilter(this);
    }

    if (initialTab >= 0 && initialTab < m_tabs->count()) {
        m_tabs->setCurrentIndex(initialTab);
    }

    auto* footerLayout = new QHBoxLayout();
    auto* aboutBtn = new QPushButton(tr("О программе"), m_card);
    aboutBtn->setIcon(QIcon("assets/icons/info.svg"));
    aboutBtn->setCursor(Qt::PointingHandCursor);
    connect(aboutBtn, &QPushButton::clicked, this, [this]() {
        ModalPanel::notify(
            this,
            tr("О программе"),
            tr("Melodia 1.0.0\n"
               "Музыкальный плеер для Linux и Windows\n\n"
               "Интерфейс Qt 6, аудиодвижок Rust и интеграции на Python.")
        );
    });

    auto* doneBtn = new QPushButton(tr("Готово"), m_card);
    doneBtn->setObjectName("accentPrimaryBtn");
    doneBtn->setMinimumWidth(110);
    doneBtn->setCursor(Qt::PointingHandCursor);
    connect(doneBtn, &QPushButton::clicked, this, &SettingsDialog::animateClose);

    footerLayout->addWidget(aboutBtn);
    footerLayout->addStretch();
    footerLayout->addWidget(doneBtn);

    cardLayout->addLayout(workspace, 1);
    cardLayout->addLayout(footerLayout);
    outerLayout->addWidget(m_card);
}

void SettingsDialog::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (!m_categoryRail || !m_tabs) return;
    const bool wide = event->size().width() >= 880;
    if (m_categoryRail->isHidden() == !wide) return;
    m_categoryRail->setVisible(wide);
    m_tabs->tabBar()->setVisible(!wide);
    UiMotion::fadeIn(wide ? m_categoryRail : m_tabs->tabBar(), 135, 0.7);
}

QWidget* SettingsDialog::createGeneralTab() {
    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setObjectName("settingsScroll");
    scrollArea->viewport()->setObjectName("settingsViewport");

    auto* page = new QWidget(scrollArea);
    page->setMaximumWidth(920);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(10);

    auto* generalBox = new QGroupBox(tr("Запуск и интерфейс"), page);
    auto* general = new QFormLayout(generalBox);
    general->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    general->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto* language = new MelodiaComboBox(generalBox);
    language->setMaximumWidth(360);
    auto* languageLabel = new QLabel(tr("Язык интерфейса"), generalBox);
    languageLabel->setBuddy(language);
    language->addItem(tr("Системный"), "system");
    language->addItem(QStringLiteral("Русский"), "ru");
    language->addItem(QStringLiteral("English"), "en");
    language->setCurrentIndex(language->findData(AppTranslator::preference()));
    auto* languageStatus = new QLabel(tr("Язык изменится при следующем запуске."), generalBox);
    languageStatus->setWordWrap(true);
    languageStatus->hide();
    connect(language, &QComboBox::activated, this, [language, languageStatus](int index) {
        AppTranslator::setPreference(language->itemData(index).toString());
        languageStatus->show();
    });
    general->addRow(languageLabel, language);
    general->addRow(languageStatus);
    m_startupTabCombo = new MelodiaComboBox(generalBox);
    m_startupTabCombo->addItem(tr("Главная"), "Home");
    m_startupTabCombo->addItem("Spotify", "Spotify");
    m_startupTabCombo->addItem(tr("Яндекс"), "Yandex");
    m_startupTabCombo->addItem(tr("Локальные"), "Local");
    m_startupTabCombo->addItem(tr("Плейлисты"), "Playlists");
    m_startupTabCombo->addItem(tr("Последняя открытая вкладка"), "Last");
    int stIdx = m_startupTabCombo->findData(m_settings->startupTab);
    if (stIdx >= 0) m_startupTabCombo->setCurrentIndex(stIdx);
    connect(m_startupTabCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_settings->startupTab = m_startupTabCombo->itemData(idx).toString();
        emit appearanceChanged();
    });

    m_startupTabCombo->setMaximumWidth(360);
    general->addRow(tr("Стартовая вкладка при запуске:"), m_startupTabCombo);
    auto* reduceMotion = new QCheckBox(tr("Уменьшить анимацию интерфейса"), generalBox);
    reduceMotion->setChecked(QSettings("Melodia", "Melodia").value("interface/reduceMotion", false).toBool());
    connect(reduceMotion, &QCheckBox::toggled, this, [this](bool reduced) {
        QSettings("Melodia", "Melodia").setValue("interface/reduceMotion", reduced);
        emit appearanceChanged();
    });
    general->addRow(reduceMotion);
    layout->addWidget(generalBox);

    auto* trayBox = new QGroupBox(tr("Автозапуск, системный трей и папка скачивания"), page);
    auto* trayLayout = new QVBoxLayout(trayBox);
    trayLayout->setSpacing(6);

    bool regAutoStart = isSystemAutoStartEnabled();
    m_settings->autoStartSystem = regAutoStart;
    m_autoStartCheck = new QCheckBox(tr("Запускать Melodia при старте системы"), trayBox);
    m_autoStartCheck->setChecked(regAutoStart);
    connect(m_autoStartCheck, &QCheckBox::toggled, this, [this](bool v) {
        if (setSystemAutoStartEnabled(v)) {
            m_settings->autoStartSystem = v;
        } else {
            const QSignalBlocker blocked(m_autoStartCheck);
            m_autoStartCheck->setChecked(isSystemAutoStartEnabled());
            ModalPanel::notify(this, tr("Автозапуск Melodia"), tr("Не удалось изменить системную настройку автозапуска."));
        }
    });

    m_closeToTrayCheck = new QCheckBox(tr("Сворачивать Melodia в системный трей при нажатии на кнопку закрытия"), trayBox);
    m_closeToTrayCheck->setChecked(m_settings->closeToTray);
    connect(m_closeToTrayCheck, &QCheckBox::toggled, this, [this](bool v) { m_settings->closeToTray = v; });

    m_trayNotifyCheck = new QCheckBox(tr("Показывать системные уведомления при переключении трека"), trayBox);
    m_trayNotifyCheck->setChecked(m_settings->trayNotifications);
    connect(m_trayNotifyCheck, &QCheckBox::toggled, this, [this](bool v) { m_settings->trayNotifications = v; });

    auto* dlRow = new QHBoxLayout();
    QString defaultDl = m_settings->downloadFolder.isEmpty()
        ? QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).filePath("Melodia_Music")
        : m_settings->downloadFolder;
    m_downloadFolderEdit = new QLineEdit(defaultDl, trayBox);
    auto* btnBrowseDl = new QPushButton(tr("Папка..."), trayBox);
    btnBrowseDl->setCursor(Qt::PointingHandCursor);
    connect(btnBrowseDl, &QPushButton::clicked, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(this, tr("Выберите папку для скачанной музыки"));
        if (!dir.isEmpty()) {
            m_settings->downloadFolder = dir;
            m_downloadFolderEdit->setText(dir);
        }
    });
    dlRow->addWidget(new QLabel(tr("Папка загрузок"), trayBox));
    dlRow->addWidget(m_downloadFolderEdit, 1);
    dlRow->addWidget(btnBrowseDl);

    trayLayout->addWidget(m_autoStartCheck);
    trayLayout->addWidget(m_closeToTrayCheck);
    trayLayout->addWidget(m_trayNotifyCheck);
    trayLayout->addLayout(dlRow);

    layout->addWidget(trayBox);
    layout->addStretch();
    page->setObjectName("settingsScrollBody");
    scrollArea->setWidget(page);
    page->setAutoFillBackground(false);
    scrollArea->viewport()->setAutoFillBackground(false);
    return scrollArea;
}

QWidget* SettingsDialog::createAppearanceTab(const QStringList& availableFonts) {
    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setObjectName("settingsScroll");
    scrollArea->viewport()->setObjectName("settingsViewport");

    auto* page = new QWidget(scrollArea);
    page->setMaximumWidth(920);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(10);

    auto* presetBox = new QGroupBox(tr("Темы"), page);
    auto* presetLayout = new QHBoxLayout(presetBox);
    presetLayout->setSpacing(8);

    struct ThemePreset {
        QString name;
        QString bg;
        QString tx;
        QString ac;
    };
    const QList<ThemePreset> melodiaPresets = {
        {"Монохром", "#000000", "#ffffff", "#ffffff"},
        {"Сакура", "#1a1326", "#f3eaff", "#ff8fb1"},
        {"Море",   "#0e1b24", "#e6f4f7", "#5fd0c4"},
        {"Лаванда","#ece8f7", "#23203a", "#6a4de0"},
        {"Неон",   "#0b0c10", "#e6edf3", "#00f2fe"}
    };

    for (const auto& pr : melodiaPresets) {
        auto* btn = new QPushButton(tr(pr.name.toUtf8().constData()), presetBox);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, pr]() {
            m_settings->presetName = pr.name;
            m_settings->bgColor = QColor(pr.bg);
            m_settings->textColor = QColor(pr.tx);
            m_settings->accentColor = QColor(pr.ac);
            updateSwatchSelection();
            emit appearanceChanged();
        });
        presetLayout->addWidget(btn);
    }

    auto* exportThemeBtn = new QPushButton(tr("📤 Экспорт JSON"), presetBox);
    exportThemeBtn->setCursor(Qt::PointingHandCursor);
    connect(exportThemeBtn, &QPushButton::clicked, this, &SettingsDialog::exportThemeToJson);

    auto* importThemeBtn = new QPushButton(tr("📥 Импорт JSON"), presetBox);
    importThemeBtn->setCursor(Qt::PointingHandCursor);
    connect(importThemeBtn, &QPushButton::clicked, this, &SettingsDialog::importThemeFromJson);

    presetLayout->addStretch();
    presetLayout->addWidget(exportThemeBtn);
    presetLayout->addWidget(importThemeBtn);

    auto* colorBox = new QGroupBox(tr("Палитра"), page);
    auto* colorGrid = new QGridLayout(colorBox);
    colorGrid->setVerticalSpacing(8);

    auto* acRow = new QHBoxLayout();
    acRow->setSpacing(7);
    const QStringList palAc = {
        "#ff8fb1", "#ff6b6b", "#ffb454", "#f7e08a", "#7be0a8",
        "#5fd0c4", "#6aa8ff", "#9d8cff", "#d58cff", "#ffffff"
    };

    for (const QString& hex : palAc) {
        auto* sw = new QPushButton(colorBox);
        sw->setFixedSize(26, 26);
        sw->setCursor(Qt::PointingHandCursor);
        sw->setProperty("swatchHex", hex.toLower());
        sw->setToolTip(tr("Акцент: ") + hex);
        connect(sw, &QPushButton::clicked, this, [this, hex]() {
            m_settings->accentColor = QColor(hex);
            updateSwatchSelection();
            emit appearanceChanged();
        });
        m_accentSwatchButtons.append(sw);
        acRow->addWidget(sw);
    }

    auto* customAcBtn = new QPushButton(tr("Свой акцент…"), colorBox);
    customAcBtn->setCursor(Qt::PointingHandCursor);
    connect(customAcBtn, &QPushButton::clicked, this, [this]() {
        QColor c = QColorDialog::getColor(m_settings->accentColor, this, "Выберите акцентный цвет");
        if (c.isValid()) {
            m_settings->accentColor = c;
            updateSwatchSelection();
            emit appearanceChanged();
        }
    });
    acRow->addWidget(customAcBtn);
    acRow->addStretch();

    auto* bgRow = new QHBoxLayout();
    bgRow->setSpacing(7);
    const QStringList palBg = {
        "#1a1326", "#0e1b24", "#12141a", "#000000", "#1d1a16", "#ece8f7", "#f4efe6", "#ffffff"
    };

    for (const QString& hex : palBg) {
        auto* sw = new QPushButton(colorBox);
        sw->setFixedSize(26, 26);
        sw->setCursor(Qt::PointingHandCursor);
        sw->setProperty("swatchHex", hex.toLower());
        sw->setToolTip(tr("Фон: ") + hex);
        connect(sw, &QPushButton::clicked, this, [this, hex]() {
            m_settings->bgColor = QColor(hex);
            double lum = 0.2126 * m_settings->bgColor.redF() +
                         0.7152 * m_settings->bgColor.greenF() +
                         0.0722 * m_settings->bgColor.blueF();
            m_settings->textColor = (lum > 0.52) ? QColor("#23203a") : QColor("#f3eaff");
            updateSwatchSelection();
            emit appearanceChanged();
        });
        m_bgSwatchButtons.append(sw);
        bgRow->addWidget(sw);
    }

    auto* customBgBtn = new QPushButton(tr("Свой фон…"), colorBox);
    customBgBtn->setCursor(Qt::PointingHandCursor);
    connect(customBgBtn, &QPushButton::clicked, this, [this]() {
        QColor c = QColorDialog::getColor(m_settings->bgColor, this, "Выберите цвет фона");
        if (c.isValid()) {
            m_settings->bgColor = c;
            double lum = 0.2126 * c.redF() + 0.7152 * c.greenF() + 0.0722 * c.blueF();
            m_settings->textColor = (lum > 0.52) ? QColor("#23203a") : QColor("#f3eaff");
            updateSwatchSelection();
            emit appearanceChanged();
        }
    });
    bgRow->addWidget(customBgBtn);
    bgRow->addStretch();

    colorGrid->addWidget(new QLabel(tr("Акцент"), colorBox), 0, 0);
    colorGrid->addLayout(acRow, 0, 1);
    colorGrid->addWidget(new QLabel(tr("Фон"), colorBox), 1, 0);
    colorGrid->addLayout(bgRow, 1, 1);

    auto* advanced = new QWidget(page);
    advanced->setObjectName("advancedAppearance");
    auto* advancedLayout = new QVBoxLayout(advanced);
    advancedLayout->setContentsMargins(0, 0, 0, 0);
    advancedLayout->setSpacing(10);
    auto* glassBox = new QGroupBox(tr("Окно и панели"), advanced);
    auto* glassGrid = new QGridLayout(glassBox);
    glassGrid->setVerticalSpacing(8);

    m_panelOpacitySlider = new QSlider(Qt::Horizontal, glassBox);
    m_panelOpacitySlider->setRange(35, 98);
    m_panelOpacitySlider->setValue(m_settings->panelOpacity);
    m_panelOpacityValLabel = new QLabel(QString::number(m_settings->panelOpacity) + "%", glassBox);
    m_panelOpacityValLabel->setMinimumWidth(42);
    connect(m_panelOpacitySlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings->panelOpacity = val;
        m_panelOpacityValLabel->setText(QString::number(val) + "%");
        scheduleAppearanceUpdate();
    });

    m_radiusSlider = new QSlider(Qt::Horizontal, glassBox);
    m_radiusSlider->setRange(6, 24);
    m_radiusSlider->setValue(m_settings->panelRadius);
    m_radiusValLabel = new QLabel(QString::number(m_settings->panelRadius) + "px", glassBox);
    m_radiusValLabel->setMinimumWidth(42);
    connect(m_radiusSlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings->panelRadius = val;
        m_radiusValLabel->setText(QString::number(val) + "px");
        scheduleAppearanceUpdate();
    });

    m_vignetteSlider = new QSlider(Qt::Horizontal, glassBox);
    m_vignetteSlider->setRange(0, 90);
    m_vignetteSlider->setValue(m_settings->vignetteIntensity);
    m_vignetteValLabel = new QLabel(QString::number(m_settings->vignetteIntensity) + "%", glassBox);
    m_vignetteValLabel->setMinimumWidth(42);
    connect(m_vignetteSlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings->vignetteIntensity = val;
        m_vignetteValLabel->setText(QString::number(val) + "%");
        scheduleAppearanceUpdate();
    });

    m_opacitySlider = new QSlider(Qt::Horizontal, glassBox);
    m_opacitySlider->setRange(0, 100);
    m_opacitySlider->setValue(m_settings->windowOpacity);
    m_opacityValLabel = new QLabel(QString::number(m_settings->windowOpacity) + "%", glassBox);
    m_opacityValLabel->setMinimumWidth(42);
    connect(m_opacitySlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings->windowOpacity = val;
        m_opacityValLabel->setText(QString::number(val) + "%");
        if (m_windowOpacityDebounceTimer) {
            m_windowOpacityDebounceTimer->start();
        } else {
            emit windowOpacityChanged(val);
        }
    });
    connect(m_opacitySlider, &QSlider::sliderReleased, this, [this]() {
        if (m_windowOpacityDebounceTimer && m_windowOpacityDebounceTimer->isActive()) {
            m_windowOpacityDebounceTimer->stop();
        }
        emit windowOpacityChanged(m_settings->windowOpacity);
        emit windowOpacitySaved();
    });

    m_transparentBgCheck = new QCheckBox(tr("Прозрачный фон окна"), glassBox);
    m_transparentBgCheck->setChecked(m_settings->transparentWindowBg);
    connect(m_transparentBgCheck, &QCheckBox::toggled, this, [this](bool checked) {
        m_settings->transparentWindowBg = checked;
        emit appearanceChanged();
    });

    m_showPlaylistCoversCheck = new QCheckBox(tr("Обложки плейлистов"), glassBox);
    m_showPlaylistCoversCheck->setChecked(m_settings->showPlaylistCovers);
    connect(m_showPlaylistCoversCheck, &QCheckBox::toggled, this, [this](bool checked) {
        m_settings->showPlaylistCovers = checked;
        emit appearanceChanged();
    });

    m_resolutionCombo = new MelodiaComboBox(glassBox);
    m_resolutionCombo->setMaximumWidth(420);
    m_resolutionCombo->addItem("1280 × 720 (HD)", QSize(1280, 720));
    m_resolutionCombo->addItem("1372 × 757 (Компактный)", QSize(1372, 757));
    m_resolutionCombo->addItem("1440 × 900 (WXGA+)", QSize(1440, 900));
    m_resolutionCombo->addItem("1600 × 900 (HD+)", QSize(1600, 900));
    m_resolutionCombo->addItem("1920 × 1080 (Full HD)", QSize(1920, 1080));
    syncResolutionComboFromSettings();
    connect(m_resolutionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        QSize sz = m_resolutionCombo->itemData(idx).toSize();
        if (sz.isValid()) {
            emit windowResolutionChanged(sz.width(), sz.height());
        }
    });

    m_glowSlider = new QSlider(Qt::Horizontal, glassBox);
    m_glowSlider->setRange(0, 100);
    m_glowSlider->setValue(m_settings->glowIntensity);
    m_glowValLabel = new QLabel(QString::number(m_settings->glowIntensity) + "%", glassBox);
    m_glowValLabel->setMinimumWidth(42);
    connect(m_glowSlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings->glowIntensity = val;
        m_glowValLabel->setText(QString::number(val) + "%");
        scheduleAppearanceUpdate();
    });

    m_borderSlider = new QSlider(Qt::Horizontal, glassBox);
    m_borderSlider->setRange(0, 80);
    m_borderSlider->setValue(m_settings->borderOpacity);
    m_borderValLabel = new QLabel(QString::number(m_settings->borderOpacity) + "%", glassBox);
    m_borderValLabel->setMinimumWidth(42);
    connect(m_borderSlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings->borderOpacity = val;
        m_borderValLabel->setText(QString::number(val) + "%");
        scheduleAppearanceUpdate();
    });

    m_dropdownOpacitySlider = new QSlider(Qt::Horizontal, glassBox);
    m_dropdownOpacitySlider->setRange(55, 100);
    m_dropdownOpacitySlider->setValue(qBound(55, m_settings->dropdownOpacity, 100));
    m_dropdownOpacityValLabel = new QLabel(QString::number(m_dropdownOpacitySlider->value()) + "%", glassBox);
    m_dropdownOpacityValLabel->setMinimumWidth(42);
    connect(m_dropdownOpacitySlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings->dropdownOpacity = val;
        m_dropdownOpacityValLabel->setText(QString::number(val) + "%");
        scheduleAppearanceUpdate();
    });

    m_fontCombo = new MelodiaComboBox(glassBox);
    QStringList allFonts = {
        "Mason Regular",
        "Google Sans",
        "Lato",
        "Noto Sans Display",
        "Noto Serif Display",
        "Noto Sans Mono",
        "Segoe UI Variable",
        "Segoe UI",
        "Consolas",
        "Georgia",
        "Trebuchet MS"
    };
    for (const QString& f : availableFonts) {
        if (!allFonts.contains(f, Qt::CaseInsensitive)) {
            allFonts.append(f);
        }
    }
    for (const QString& f : allFonts) {
        m_fontCombo->addItem(f, f);
    }
    int currentFontIdx = m_fontCombo->findData(m_settings->fontFamily);
    if (currentFontIdx >= 0) m_fontCombo->setCurrentIndex(currentFontIdx);
    connect(m_fontCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_settings->fontFamily = m_fontCombo->itemData(idx).toString();
        emit appearanceChanged();
    });

    m_fontSizeCombo = new MelodiaComboBox(glassBox);
    m_fontSizeCombo->addItem(tr("Малый (9 pt)"), 0);
    m_fontSizeCombo->addItem(tr("Средний (10 pt)"), 1);
    m_fontSizeCombo->addItem(tr("Крупный (11 pt)"), 2);
    m_fontSizeCombo->setCurrentIndex(qBound(0, m_settings->fontSizeMode, 2));
    connect(m_fontSizeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_settings->fontSizeMode = qBound(0, idx, 2);
        emit appearanceChanged();
    });

    m_wallpaperEdit = new QLineEdit(m_settings->wallpaperPath, glassBox);
    auto* browseWpBtn = new QPushButton(tr("Выбрать..."), glassBox);
    auto* clearWpBtn = new QPushButton(tr("Сбросить"), glassBox);

    connect(browseWpBtn, &QPushButton::clicked, this, [this]() {
        QString file = QFileDialog::getOpenFileName(
            this, tr("Выберите фоновые обои"), "", "Images (*.png *.jpg *.jpeg *.webp)"
        );
        if (!file.isEmpty()) {
            m_wallpaperEdit->setText(file);
            m_settings->wallpaperPath = file;
            emit appearanceChanged();
        }
    });
    connect(clearWpBtn, &QPushButton::clicked, this, [this]() {
        m_wallpaperEdit->clear();
        m_settings->wallpaperPath.clear();
        emit appearanceChanged();
    });

    glassGrid->addWidget(new QLabel(tr("Непрозрачность панелей (--op):"), glassBox), 0, 0);
    glassGrid->addWidget(m_panelOpacitySlider, 0, 1, 1, 2);
    glassGrid->addWidget(m_panelOpacityValLabel, 0, 3);

    glassGrid->addWidget(new QLabel(tr("Скругление углов (--r):"), glassBox), 1, 0);
    glassGrid->addWidget(m_radiusSlider, 1, 1, 1, 2);
    glassGrid->addWidget(m_radiusValLabel, 1, 3);

    glassGrid->addWidget(new QLabel(tr("Непрозрачность фона окна:"), glassBox), 3, 0);
    glassGrid->addWidget(m_opacitySlider, 3, 1, 1, 2);
    glassGrid->addWidget(m_opacityValLabel, 3, 3);

    glassGrid->addWidget(new QLabel(tr("Режим стекла и списков:"), glassBox), 4, 0);
    auto* glassOptions = new QVBoxLayout;
    glassOptions->setSpacing(4);
    glassOptions->addWidget(m_transparentBgCheck);
    glassOptions->addWidget(m_showPlaylistCoversCheck);
    glassGrid->addLayout(glassOptions, 4, 1, 1, 3);

    glassGrid->addWidget(new QLabel(tr("Разрешение окна:"), glassBox), 5, 0);
    glassGrid->addWidget(m_resolutionCombo, 5, 1, 1, 3);

    glassGrid->addWidget(new QLabel(tr("Свечение акцента (--glow):"), glassBox), 6, 0);
    glassGrid->addWidget(m_glowSlider, 6, 1, 1, 2);
    glassGrid->addWidget(m_glowValLabel, 6, 3);

    glassGrid->addWidget(new QLabel(tr("Контур панелей (--border):"), glassBox), 7, 0);
    glassGrid->addWidget(m_borderSlider, 7, 1, 1, 2);
    glassGrid->addWidget(m_borderValLabel, 7, 3);

    glassGrid->addWidget(new QLabel(tr("Непрозрачность выпадающих списков:"), glassBox), 8, 0);
    glassGrid->addWidget(m_dropdownOpacitySlider, 8, 1, 1, 2);
    glassGrid->addWidget(m_dropdownOpacityValLabel, 8, 3);

    auto* personalBox = new QGroupBox(tr("Обои и шрифт"), advanced);
    auto* personalGrid = new QGridLayout(personalBox);
    personalGrid->setVerticalSpacing(8);
    personalGrid->addWidget(new QLabel(tr("Гарнитура и размер шрифта:"), personalBox), 2, 0);
    personalGrid->addWidget(m_fontCombo, 2, 1);
    personalGrid->addWidget(m_fontSizeCombo, 2, 2, 1, 2);

    personalGrid->addWidget(new QLabel(tr("Картинка обоев:"), personalBox), 0, 0);
    personalGrid->addWidget(m_wallpaperEdit, 0, 1);
    personalGrid->addWidget(browseWpBtn, 0, 2);
    personalGrid->addWidget(clearWpBtn, 0, 3);

    personalGrid->addWidget(new QLabel(tr("Затемнение обоев (--dim):"), personalBox), 1, 0);
    personalGrid->addWidget(m_vignetteSlider, 1, 1, 1, 2);
    personalGrid->addWidget(m_vignetteValLabel, 1, 3);

    auto* resetAppearance = new QPushButton(tr("Сбросить оформление"), page);
    connect(resetAppearance, &QPushButton::clicked, this, [this] {
        const AppSettings defaults;
        m_settings->presetName = defaults.presetName;
        m_settings->themePath = defaults.themePath;
        m_settings->bgColor = defaults.bgColor;
        m_settings->textColor = defaults.textColor;
        m_settings->accentColor = defaults.accentColor;
        m_settings->wallpaperPath.clear();
        m_settings->panelOpacity = defaults.panelOpacity;
        m_settings->panelRadius = defaults.panelRadius;
        m_settings->windowOpacity = defaults.windowOpacity;
        m_settings->transparentWindowBg = defaults.transparentWindowBg;
        m_settings->showPlaylistCovers = defaults.showPlaylistCovers;
        m_settings->vignetteIntensity = defaults.vignetteIntensity;
        m_settings->glowIntensity = defaults.glowIntensity;
        m_settings->borderOpacity = defaults.borderOpacity;
        m_settings->dropdownOpacity = defaults.dropdownOpacity;
        m_settings->fontFamily = defaults.fontFamily;
        m_settings->fontSizeMode = defaults.fontSizeMode;
        syncAppearanceControlsFromSettings();
        updateSwatchSelection();
        emit appearanceChanged();
    });

    layout->addWidget(presetBox);
    layout->addWidget(colorBox);
    auto* advancedToggle = new QToolButton(page);
    advancedToggle->setObjectName("advancedAppearanceToggle");
    advancedToggle->setText(tr("Расширенное оформление"));
    advancedToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    advancedToggle->setArrowType(Qt::RightArrow);
    advancedToggle->setCheckable(true);
    advancedToggle->setCursor(Qt::PointingHandCursor);
    advanced->hide();
    connect(advancedToggle, &QToolButton::toggled, advanced, [advanced, advancedToggle](bool open) {
        advancedToggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        UiMotion::setExpanded(advanced, open);
    });
    advancedLayout->addWidget(glassBox);
    advancedLayout->addWidget(personalBox);
    advancedLayout->addWidget(resetAppearance, 0, Qt::AlignLeft);
    layout->addWidget(advancedToggle, 0, Qt::AlignLeft);
    layout->addWidget(advanced);
    layout->addStretch();

    updateSwatchSelection();
    page->setObjectName("settingsScrollBody");
    scrollArea->setWidget(page);
    page->setAutoFillBackground(false);
    scrollArea->viewport()->setAutoFillBackground(false);
    return scrollArea;
}

void SettingsDialog::exportThemeToJson() {
    QString filePath = QFileDialog::getSaveFileName(
        this, tr("Экспортировать тему Melodia в JSON"), "melodia_theme.json", "JSON Theme (*.json)"
    );
    if (filePath.isEmpty()) return;

    QJsonObject obj;
    obj["preset_name"] = m_settings->presetName;
    obj["bg_color"] = m_settings->bgColor.name();
    obj["text_color"] = m_settings->textColor.name();
    obj["accent_color"] = m_settings->accentColor.name();
    obj["panel_opacity"] = m_settings->panelOpacity;
    obj["panel_radius"] = m_settings->panelRadius;
    obj["vignette_intensity"] = m_settings->vignetteIntensity;
    obj["window_opacity"] = m_settings->windowOpacity;
    obj["glow_intensity"] = m_settings->glowIntensity;
    obj["border_opacity"] = m_settings->borderOpacity;
    obj["dropdown_opacity"] = m_settings->dropdownOpacity;
    obj["font_family"] = m_settings->fontFamily;
    obj["font_size_mode"] = m_settings->fontSizeMode;
    obj["wallpaper_path"] = m_settings->wallpaperPath;

    QFile f(filePath);
    if (f.open(QFile::WriteOnly)) {
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    }
}

void SettingsDialog::importThemeFromJson() {
    QString filePath = QFileDialog::getOpenFileName(
        this, tr("Импортировать тему Melodia из JSON"), "", "JSON Theme (*.json)"
    );
    if (filePath.isEmpty()) return;

    QFile f(filePath);
    if (!f.open(QFile::ReadOnly)) return;

    QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
    if (obj.isEmpty()) return;

    m_settings->presetName = obj["preset_name"].toString(m_settings->presetName);
    m_settings->bgColor = QColor(obj["bg_color"].toString(m_settings->bgColor.name()));
    m_settings->textColor = QColor(obj["text_color"].toString(m_settings->textColor.name()));
    m_settings->accentColor = QColor(obj["accent_color"].toString(m_settings->accentColor.name()));
    m_settings->panelOpacity = obj["panel_opacity"].toInt(m_settings->panelOpacity);
    m_settings->panelRadius = obj["panel_radius"].toInt(m_settings->panelRadius);
    m_settings->vignetteIntensity = obj["vignette_intensity"].toInt(m_settings->vignetteIntensity);
    m_settings->windowOpacity = obj["window_opacity"].toInt(m_settings->windowOpacity);
    m_settings->transparentWindowBg = obj["transparent_window_bg"].toBool(m_settings->transparentWindowBg);
    m_settings->glowIntensity = obj["glow_intensity"].toInt(m_settings->glowIntensity);
    m_settings->borderOpacity = obj["border_opacity"].toInt(m_settings->borderOpacity);
    m_settings->dropdownOpacity = qBound(55, obj["dropdown_opacity"].toInt(m_settings->dropdownOpacity), 100);
    m_settings->fontFamily = obj["font_family"].toString(m_settings->fontFamily);
    m_settings->fontSizeMode = qBound(0, obj["font_size_mode"].toInt(m_settings->fontSizeMode), 2);
    m_settings->wallpaperPath = obj["wallpaper_path"].toString(m_settings->wallpaperPath);

    syncAppearanceControlsFromSettings();
    updateSwatchSelection();
    emit appearanceChanged();
}

void SettingsDialog::syncAppearanceControlsFromSettings() {
    if (m_panelOpacitySlider) m_panelOpacitySlider->setValue(m_settings->panelOpacity);
    if (m_radiusSlider) m_radiusSlider->setValue(m_settings->panelRadius);
    if (m_vignetteSlider) m_vignetteSlider->setValue(m_settings->vignetteIntensity);
    if (m_opacitySlider) m_opacitySlider->setValue(m_settings->windowOpacity);
    if (m_transparentBgCheck) m_transparentBgCheck->setChecked(m_settings->transparentWindowBg);
    if (m_showPlaylistCoversCheck) m_showPlaylistCoversCheck->setChecked(m_settings->showPlaylistCovers);
    if (m_glowSlider) m_glowSlider->setValue(m_settings->glowIntensity);
    if (m_borderSlider) m_borderSlider->setValue(m_settings->borderOpacity);
    if (m_dropdownOpacitySlider) m_dropdownOpacitySlider->setValue(qBound(55, m_settings->dropdownOpacity, 100));
    if (m_wallpaperEdit) m_wallpaperEdit->setText(m_settings->wallpaperPath);
    if (m_fontSizeCombo) m_fontSizeCombo->setCurrentIndex(qBound(0, m_settings->fontSizeMode, 2));
    if (m_fontCombo) {
        int idx = m_fontCombo->findData(m_settings->fontFamily);
        if (idx >= 0) m_fontCombo->setCurrentIndex(idx);
    }
}

void SettingsDialog::updateSwatchSelection() {
    QString currentAc = m_settings->accentColor.name().toLower();
    for (QPushButton* b : m_accentSwatchButtons) {
        QString hex = b->property("swatchHex").toString();
        bool sel = (hex == currentAc);
        b->setStyleSheet(QString(
            "QPushButton { background-color: %1; border-radius: 13px; border: %2; padding: 0px; }"
            "QPushButton:hover { border: 2px solid #ffffff; }"
        ).arg(hex, sel ? "2.5px solid #ffffff" : "1.5px solid rgba(255,255,255,60)"));
    }

    QString currentBg = m_settings->bgColor.name().toLower();
    for (QPushButton* b : m_bgSwatchButtons) {
        QString hex = b->property("swatchHex").toString();
        bool sel = (hex == currentBg);
        b->setStyleSheet(QString(
            "QPushButton { background-color: %1; border-radius: 13px; border: %2; padding: 0px; }"
            "QPushButton:hover { border: 2px solid %3; }"
        ).arg(hex,
              sel ? QString("2.5px solid %1").arg(m_settings->accentColor.name()) : "1.5px solid rgba(160,160,180,80)",
              m_settings->accentColor.name()));
    }
}

QWidget* SettingsDialog::createAudioEqTab() {
    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setObjectName("settingsScroll");
    scrollArea->viewport()->setObjectName("settingsViewport");

    auto* page = new QWidget(scrollArea);
    page->setMaximumWidth(760);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(12);

    auto* presetBox = new QGroupBox(tr("Профиль звука"), page);
    auto* presetMainLayout = new QVBoxLayout(presetBox);
    presetMainLayout->setSpacing(8);

    struct EqPresetDef {
        QString name;
        QVector<int> bands;
    };
    const QList<EqPresetDef> builtInPresets = {
        {"Flat",        { 0,  0,  0,  0,  0,  0,  0,  0,  0,  0}},
        {"Bass Boost",  { 6,  5,  4,  2,  0,  0,  0,  0,  0,  0}},
        {"Deep Bass",   { 8,  7,  5,  2, -1, -1,  0,  1,  2,  2}},
        {"Club",        { 0,  0,  4,  5,  5,  5,  3,  0,  0,  0}},
        {"Electronic",  { 5,  4,  1,  0, -2,  2,  1,  2,  5,  6}},
        {"Rock",        { 5,  3, -2, -4, -1,  2,  4,  6,  6,  6}},
        {"Pop",         {-1,  2,  4,  5,  3,  0, -1, -1,  2,  3}},
        {"Hip-Hop",     { 6,  5,  2,  3, -1, -1,  2,  0,  2,  4}},
        {"Vocal",       {-2, -3, -2,  1,  4,  5,  5,  3,  1,  0}},
        {"Acoustic",    { 4,  4,  3,  1,  2,  2,  3,  4,  3,  2}},
        {"Classical",   { 0,  0,  0,  0,  0,  0, -2, -2, -2, -4}},
        {"Night Mode",  {-5, -3,  0,  2,  3,  3,  2,  0, -2, -4}},
        {"Headphones",  { 4,  6,  4, -1, -2,  1,  3,  5,  6,  4}}
    };

    auto* presets = new MelodiaComboBox(presetBox);
    presets->setObjectName("eqPresetCombo");
    presets->setMaximumWidth(280);
    presets->addItem(tr("Выберите пресет"));
    for (const auto& preset : builtInPresets) presets->addItem(preset.name, preset.name);

    m_customPresetsCombo = new MelodiaComboBox(presetBox);
    m_customPresetsCombo->setMaximumWidth(280);
    rebuildEqPresetButtons();
    const int builtInIndex = presets->findData(m_settings->eqPresetName);
    const int customIndex = m_customPresetsCombo->findData(m_settings->eqPresetName);
    presets->setCurrentIndex(qMax(0, builtInIndex));
    m_customPresetsCombo->setCurrentIndex(qMax(0, customIndex));

    connect(presets, &QComboBox::activated, this, [this, presets, builtInPresets](int index) {
        if (index == 0) return;
        const auto& preset = builtInPresets.at(index - 1);
        m_customPresetsCombo->setCurrentIndex(0);
        applyEqPresetVector(preset.name, preset.bands);
    });
    connect(m_customPresetsCombo, &QComboBox::activated, this, [this, presets](int index) {
        if (index == 0) return;
        const QString key = m_customPresetsCombo->currentData().toString();
        presets->setCurrentIndex(0);
        applyEqPresetVector(key, m_settings->customEqPresets.value(key));
    });

    auto* btnSaveCustom = new QPushButton(tr("Сохранить пресет…"), presetBox);
    btnSaveCustom->setCursor(Qt::PointingHandCursor);
    connect(btnSaveCustom, &QPushButton::clicked, this, [this, presets]() {
        bool ok = false;
        QString name = ModalPanel::getText(
            this, tr("Сохранить пресет эквалайзера"), tr("Название пресета"), QLineEdit::Normal, tr("Мой звук"), &ok
        );
        if (ok && !name.trimmed().isEmpty()) {
            QString clean = name.trimmed();
            m_settings->customEqPresets[clean] = m_settings->eqBandsDb;
            m_settings->eqPresetName = clean;
            rebuildEqPresetButtons();
            m_customPresetsCombo->setCurrentIndex(m_customPresetsCombo->findData(clean));
            presets->setCurrentIndex(0);
            emit eq10BandChanged();
        }
    });

    auto* presetControls = new QGridLayout;
    auto* factoryLabel = new QLabel(tr("Готовые пресеты"), presetBox);
    auto* customLabel = new QLabel(tr("Мои пресеты"), presetBox);
    factoryLabel->setBuddy(presets);
    customLabel->setBuddy(m_customPresetsCombo);
    presetControls->addWidget(factoryLabel, 0, 0);
    presetControls->addWidget(customLabel, 0, 1);
    presetControls->addWidget(presets, 1, 0);
    presetControls->addWidget(m_customPresetsCombo, 1, 1);
    presetControls->addWidget(btnSaveCustom, 1, 2, Qt::AlignLeft);
    presetControls->setColumnStretch(0, 1);
    presetControls->setColumnStretch(1, 1);
    presetMainLayout->addLayout(presetControls);

    auto* bandsBox = new QGroupBox(tr("Полосы частот · −12…+12 дБ"), page);
    auto* bandsVLayout = new QVBoxLayout(bandsBox);
    auto* bandsPanel = new QWidget(bandsBox);
    bandsPanel->setMaximumWidth(640);
    auto* bandsHLayout = new QHBoxLayout(bandsPanel);
    bandsHLayout->setContentsMargins(0, 0, 0, 0);
    bandsHLayout->setSpacing(4);

    const QStringList freqLabels = {
        "32Hz", "64Hz", "125Hz", "250Hz", "500Hz", "1kHz", "2kHz", "4kHz", "8kHz", "16kHz"
    };

    m_eqBandSliders.clear();
    m_eqBandValueLabels.clear();

    for (int i = 0; i < 10; ++i) {
        auto* col = new QVBoxLayout();
        col->setAlignment(Qt::AlignHCenter);

        int initVal = (i < m_settings->eqBandsDb.size()) ? m_settings->eqBandsDb[i] : 0;
        auto* valLbl = new QLabel((initVal > 0 ? "+" : "") + QString::number(initVal), bandsBox);
        valLbl->setAlignment(Qt::AlignCenter);
        valLbl->setMinimumWidth(30);
        valLbl->setObjectName("eqBandValue");

        auto* slider = new QSlider(Qt::Vertical, bandsBox);
        slider->setRange(-12, 12);
        slider->setValue(initVal);
        slider->setFixedHeight(108);
        slider->setAccessibleName(freqLabels[i]);
        slider->setCursor(Qt::PointingHandCursor);

        auto* freqLbl = new QLabel(freqLabels[i], bandsBox);
        freqLbl->setAlignment(Qt::AlignCenter);
        freqLbl->setObjectName("eqBandFrequency");

        connect(slider, &QSlider::valueChanged, this, [this, i, valLbl, presets](int v) {
            if (i < m_settings->eqBandsDb.size()) {
                m_settings->eqBandsDb[i] = v;
                m_settings->eqPresetName.clear();
            }
            valLbl->setText((v > 0 ? "+" : "") + QString::number(v));
            presets->setCurrentIndex(0);
            m_customPresetsCombo->setCurrentIndex(0);
            emit eq10BandChanged();
        });

        m_eqBandSliders.append(slider);
        m_eqBandValueLabels.append(valLbl);

        col->addWidget(valLbl);
        col->addWidget(slider, 0, Qt::AlignHCenter);
        col->addWidget(freqLbl);
        bandsHLayout->addLayout(col);
    }

    bandsVLayout->addWidget(bandsPanel);

    auto* preampRow = new QHBoxLayout();
    m_preampSlider = new QSlider(Qt::Horizontal, bandsBox);
    m_preampSlider->setRange(-12, 12);
    m_preampSlider->setMaximumWidth(380);
    m_preampSlider->setAccessibleName(tr("Предусиление"));
    m_preampSlider->setValue(m_settings->eqPreampDb);
    m_preampValueLabel = new QLabel(
        (m_settings->eqPreampDb > 0 ? "+" : "") + QString::number(m_settings->eqPreampDb) + " dB", bandsBox
    );
    m_preampValueLabel->setMinimumWidth(52);

    connect(m_preampSlider, &QSlider::valueChanged, this, [this](int val) {
        m_settings->eqPreampDb = val;
        m_preampValueLabel->setText((val > 0 ? "+" : "") + QString::number(val) + " dB");
        emit eq10BandChanged();
    });

    preampRow->addWidget(new QLabel(tr("Предусиление"), bandsBox));
    preampRow->addWidget(m_preampSlider, 1);
    preampRow->addWidget(m_preampValueLabel);
    preampRow->addStretch();
    bandsVLayout->addSpacing(6);
    bandsVLayout->addLayout(preampRow);

    auto* description = new QLabel(tr("Эквалайзер применяется к локальным трекам и Яндекс Музыке. Spotify воспроизводится через Soloist."), page);
    description->setObjectName("modalHintLabel");
    description->setWordWrap(true);
    layout->addWidget(description);
    layout->addWidget(bandsBox);
    layout->addWidget(presetBox);
    layout->addStretch();
    page->setObjectName("settingsScrollBody");
    scrollArea->setWidget(page);
    page->setAutoFillBackground(false);
    scrollArea->viewport()->setAutoFillBackground(false);
    return scrollArea;
}

void SettingsDialog::applyEqPresetVector(const QString& presetName, const QVector<int>& vals) {
    if (vals.size() != 10) return;
    m_settings->eqPresetName = presetName;
    m_settings->eqBandsDb = vals;

    for (int i = 0; i < 10 && i < m_eqBandSliders.size(); ++i) {
        m_eqBandSliders[i]->blockSignals(true);
        m_eqBandSliders[i]->setValue(vals[i]);
        m_eqBandSliders[i]->blockSignals(false);
        if (i < m_eqBandValueLabels.size()) {
            m_eqBandValueLabels[i]->setText((vals[i] > 0 ? "+" : "") + QString::number(vals[i]));
        }
    }
    emit eq10BandChanged();
}

void SettingsDialog::rebuildEqPresetButtons() {
    if (!m_customPresetsCombo) return;
    m_customPresetsCombo->clear();
    const bool hasPresets = !m_settings->customEqPresets.isEmpty();
    m_customPresetsCombo->addItem(hasPresets ? tr("Выберите пресет") : tr("Нет сохранённых пресетов"));
    m_customPresetsCombo->setEnabled(hasPresets);
    for (auto it = m_settings->customEqPresets.constBegin(); it != m_settings->customEqPresets.constEnd(); ++it) {
        m_customPresetsCombo->addItem(it.key(), it.key());
    }
}

QWidget* SettingsDialog::createAccountsTab() {
    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setObjectName("settingsScroll");
    scrollArea->viewport()->setObjectName("settingsViewport");

    auto* page = new QWidget(scrollArea);
    page->setMaximumWidth(920);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(12);

    m_authStatusLabel = new QLabel(
        "", page
    );
    m_authStatusLabel->setWordWrap(true);
    m_authStatusLabel->setObjectName("authStatusBanner");
    m_authStatusLabel->hide();

    auto* ymBox = new QGroupBox(tr("Яндекс Музыка"), page);
    auto* ymLayout = new QVBoxLayout(ymBox);

    auto* ymHelp = new QLabel(
        tr("Откройте вход в Яндекс. После авторизации нажмите «Подключить» и вставьте токен или адресную строку с токеном."),
        ymBox
    );
    ymHelp->setWordWrap(true);

    auto* ymBtnRow = new QHBoxLayout();
    auto* ymBrowserBtn = new QPushButton(tr("Открыть вход в Яндекс"), ymBox);
    auto* ymConnectBtn = new QPushButton(tr("Подключить"), ymBox);
    ymConnectBtn->setObjectName("accentPrimaryBtn");

    connect(ymBrowserBtn, &QPushButton::clicked, this, &SettingsDialog::yandexBrowserLoginRequested);
    connect(ymConnectBtn, &QPushButton::clicked, this, [this]() {
        const auto token = ModalPanel::getText(this, tr("Яндекс Музыка"),
            tr("Вставьте OAuth-токен или ссылку #access_token=..."),
            QLineEdit::Password, m_settings->yandexToken).trimmed();
        if (!token.isEmpty()) emit yandexAuthRequested(token);
    });

    ymBtnRow->addWidget(ymBrowserBtn);
    ymBtnRow->addWidget(ymConnectBtn);
    auto* ymSyncBtn = new QPushButton(tr("Синхронизировать"), ymBox);
    connect(ymSyncBtn, &QPushButton::clicked, this, &SettingsDialog::yandexSyncRequested);
    ymBtnRow->addWidget(ymSyncBtn);
    ymBtnRow->addStretch();
    ymLayout->addWidget(ymHelp);
    ymLayout->addLayout(ymBtnRow);

    auto* spBox = new QGroupBox("Spotify", page);
    auto* spLayout = new QVBoxLayout(spBox);
    spLayout->setSpacing(10);

    m_soloistStatus = new QLabel(tr("Spotify не подключён"), spBox);
    m_soloistStatus->setObjectName("soloistStatus");
    m_soloistStatus->setWordWrap(true);
    m_soloistStatus->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    m_soloistStatus->setTextFormat(Qt::PlainText);
    auto* spButtons = new QHBoxLayout();
    m_soloistConnect = new QPushButton(tr("Подключить"), spBox);
    m_soloistConnect->setObjectName("accentPrimaryBtn");
    m_soloistRemove = new QPushButton(tr("Удалить ключ"), spBox);
    m_soloistRemove->setObjectName("settingsLink");
    m_soloistRemove->hide();
    spButtons->addWidget(m_soloistConnect);
    auto* spSyncBtn = new QPushButton(tr("Синхронизировать"), spBox);
    connect(spSyncBtn, &QPushButton::clicked, this, &SettingsDialog::spotifySyncRequested);
    spButtons->addWidget(spSyncBtn);
    spButtons->addStretch();
    spButtons->addWidget(m_soloistRemove);

    auto* keyLink = new QPushButton(tr("Получить персональный ключ"), spBox);
    keyLink->setObjectName("settingsLink");
    keyLink->setCursor(Qt::PointingHandCursor);
    connect(keyLink, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl("https://developer.spotify.com/dashboard/soloist"));
    });
    spLayout->addWidget(m_soloistStatus);
    spLayout->addLayout(spButtons);
    spLayout->addWidget(keyLink, 0, Qt::AlignLeft);

    connect(m_soloistConnect, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const bool hasKey = !m_soloistRemove->isHidden();
        const auto key = ModalPanel::getText(this, "Spotify Soloist",
            hasKey ? tr("Введите новый ключ для замены или оставьте поле пустым для повторного подключения.")
                   : tr("Персональный API-ключ Spotify Soloist"),
            QLineEdit::Password, {}, &ok).trimmed();
        if (ok && (hasKey || !key.isEmpty())) emit soloistConnectRequested(key);
    });
    connect(m_soloistRemove, &QPushButton::clicked, this, [this] {
        if (ModalPanel::confirm(this, "Spotify", tr("Удалить сохранённый ключ Soloist с этого устройства?"))) {
            emit soloistRemoveRequested();
        }
    });

    auto* transferBox = new QGroupBox(tr("Перенос медиатеки"), page);
    auto* transferLayout = new QHBoxLayout(transferBox);
    auto* transferDesc = new QLabel(
        tr("Импорт любимых треков, плейлистов Spotify, ссылок или файлов (.txt / .csv / .json)."),
        transferBox
    );
    transferDesc->setWordWrap(true);
    auto* openTransferBtn = new QPushButton(tr("Открыть мастер переноса"), transferBox);
    openTransferBtn->setCursor(Qt::PointingHandCursor);
    connect(openTransferBtn, &QPushButton::clicked, this, &SettingsDialog::openLibraryTransferRequested);
    transferLayout->addWidget(transferDesc, 1);
    transferLayout->addWidget(openTransferBtn, 0);

    layout->addWidget(spBox);
    layout->addWidget(m_authStatusLabel);
    layout->addWidget(ymBox);
    layout->addWidget(transferBox);
    layout->addStretch();
    page->setObjectName("settingsScrollBody");
    scrollArea->setWidget(page);
    page->setAutoFillBackground(false);
    scrollArea->viewport()->setAutoFillBackground(false);
    return scrollArea;
}

QWidget* SettingsDialog::createIntegrationsTab() {
    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setObjectName("settingsScroll");
    scrollArea->viewport()->setObjectName("settingsViewport");

    auto* page = new QWidget(scrollArea);
    page->setMaximumWidth(920);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(12);

    auto* profileBox = new QGroupBox(tr("Профиль слушателя"), page);
    auto* profileLayout = new QHBoxLayout(profileBox);
    profileLayout->setSpacing(16);

    m_avatarPreviewLabel = new QLabel(profileBox);
    m_avatarPreviewLabel->setFixedSize(68, 68);
    m_avatarPreviewLabel->setPixmap(
        createCircularAvatarPixmap(m_settings->userAvatarPath, 68, m_settings->accentColor)
    );

    auto* profileForm = new QFormLayout;
    profileForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    profileForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    m_nicknameEdit = new QLineEdit(m_settings->userNickname, profileBox);
    m_nicknameEdit->setPlaceholderText(tr("Ваш никнейм (например, CyberListener)"));

    m_statusTextEdit = new QLineEdit(m_settings->userStatusText, profileBox);
    m_statusTextEdit->setPlaceholderText(tr("Ваша подпись / статус для Discord Rich Presence..."));

    auto* btnChooseAvatar = new QPushButton(tr("Выбрать аватар…"), profileBox);
    btnChooseAvatar->setCursor(Qt::PointingHandCursor);
    connect(btnChooseAvatar, &QPushButton::clicked, this, [this]() {
        QString file = QFileDialog::getOpenFileName(
            this, tr("Выберите изображение аватара"), "", "Images (*.png *.jpg *.jpeg *.webp)"
        );
        if (!file.isEmpty()) {
            const auto image = cropAvatar(this, file, tr("Кадрирование аватара"), tr("Использовать фото"));
            if (image.isNull()) return;
            QDir().mkpath("config");
            const QString savedCirclePath = "config/user_avatar_circle.png";
            QSaveFile output(savedCirclePath);
            if (!output.open(QIODevice::WriteOnly) || !image.save(&output, "PNG") || !output.commit()) {
                ModalPanel::notify(this, tr("Кадрирование аватара"), tr("Не удалось сохранить изображение"));
                return;
            }

            m_settings->userAvatarPath = savedCirclePath;
            m_avatarPreviewLabel->setPixmap(
                createCircularAvatarPixmap(savedCirclePath, 68, m_settings->accentColor)
            );
            emit userProfileChanged();
        }
    });

    auto* btnSaveProfile = new QPushButton(tr("Применить профиль"), profileBox);
    btnSaveProfile->setObjectName("accentPrimaryBtn");
    btnSaveProfile->setCursor(Qt::PointingHandCursor);
    connect(btnSaveProfile, &QPushButton::clicked, this, [this]() {
        m_settings->userNickname = m_nicknameEdit->text().trimmed();
        m_settings->userStatusText = m_statusTextEdit->text().trimmed();
        emit userProfileChanged();
        emit discordConfigChanged(m_settings->discordRpcEnabled, m_settings->discordClientId);
    });

    profileForm->addRow(tr("Никнейм"), m_nicknameEdit);
    profileForm->addRow(tr("Статус"), m_statusTextEdit);
    auto* profileActions = new QHBoxLayout;
    profileActions->addWidget(btnChooseAvatar);
    profileActions->addWidget(btnSaveProfile);
    profileActions->addStretch();
    auto* profileFields = new QVBoxLayout;
    profileFields->addLayout(profileForm);
    profileFields->addLayout(profileActions);

    profileLayout->addWidget(m_avatarPreviewLabel, 0, Qt::AlignTop);
    profileLayout->addLayout(profileFields, 1);

    auto* discordBox = new QGroupBox(tr("Подключение к Discord Rich Presence"), page);
    auto* discordLayout = new QGridLayout(discordBox);

    m_discordEnableCheck = new QCheckBox(tr("Показывать текущий трек в Discord"), discordBox);
    m_discordEnableCheck->setChecked(m_settings->discordRpcEnabled);

    m_discordIdEdit = new QLineEdit(m_settings->discordClientId, discordBox);
    m_discordIdEdit->setPlaceholderText("Discord Application Client ID");

    auto* applyDiscordBtn = new QPushButton(tr("Сохранить и перезапустить Discord RPC"), discordBox);
    connect(applyDiscordBtn, &QPushButton::clicked, this, [this]() {
        m_settings->userNickname = m_nicknameEdit->text().trimmed();
        m_settings->userStatusText = m_statusTextEdit->text().trimmed();
        m_settings->discordRpcEnabled = m_discordEnableCheck->isChecked();
        m_settings->discordClientId = m_discordIdEdit->text().trimmed();
        emit userProfileChanged();
        emit discordConfigChanged(m_settings->discordRpcEnabled, m_settings->discordClientId);
    });

    discordLayout->addWidget(m_discordEnableCheck, 0, 0, 1, 2);
    discordLayout->addWidget(new QLabel(tr("ID приложения"), discordBox), 1, 0);
    discordLayout->addWidget(m_discordIdEdit, 1, 1);
    discordLayout->addWidget(applyDiscordBtn, 2, 1, Qt::AlignLeft);

    auto* gistBox = new QGroupBox(tr("Синхронизация профиля через GitHub"), page);
    auto* gistGrid = new QGridLayout(gistBox);
    gistGrid->setVerticalSpacing(7);

    auto* btnUploadGist = new QPushButton(tr("Создать копию"), gistBox);
    btnUploadGist->setObjectName("accentPrimaryBtn");
    btnUploadGist->setCursor(Qt::PointingHandCursor);

    auto* btnDownloadGist = new QPushButton(tr("Восстановить копию"), gistBox);
    btnDownloadGist->setCursor(Qt::PointingHandCursor);

    m_cloudSyncStatusLabel = new QLabel(
        tr("Резервная копия оформления, плейлистов и истории в GitHub Gist."),
        gistBox
    );
    m_cloudSyncStatusLabel->setObjectName("modalHintLabel");
    m_cloudSyncStatusLabel->setWordWrap(true);

    const auto requestAccess = [this](const QString& idPrompt, bool requireId) {
        return ModalPanel::credentials(this, "GitHub Cloud", tr("Токен GitHub с правом gist"),
            idPrompt, m_settings->githubToken, m_settings->githubGistId, requireId);
    };
    connect(btnUploadGist, &QPushButton::clicked, this, [this, requestAccess] {
        const auto access = requestAccess(tr("ID резервной копии Gist (пусто для создания новой)"), false);
        if (!access) return;
        m_cloudSyncStatusLabel->setText(tr("Отправка профиля в GitHub Gist…"));
        emit gistUploadRequested(access->first, access->second);
    });
    connect(btnDownloadGist, &QPushButton::clicked, this, [this, requestAccess] {
        const auto access = requestAccess(tr("ID резервной копии Gist"), true);
        if (!access) return;
        m_cloudSyncStatusLabel->setText(tr("Загрузка профиля из GitHub Gist…"));
        emit gistDownloadRequested(access->first, access->second);
    });
    auto* btnCheckGithub = new QPushButton(tr("Проверить GitHub"), gistBox);
    btnCheckGithub->setCursor(Qt::PointingHandCursor);
    connect(btnCheckGithub, &QPushButton::clicked, this, [this, requestAccess] {
        const auto access = requestAccess({}, false);
        if (!access) return;
        m_cloudSyncStatusLabel->setText(tr("Проверка соединения с GitHub…"));
        emit githubCheckRequested(access->first);
    });
    auto* gistActions = new QHBoxLayout;
    gistActions->addWidget(btnUploadGist);
    gistActions->addWidget(btnDownloadGist);
    gistActions->addWidget(btnCheckGithub);
    gistActions->addStretch();
    gistGrid->addWidget(m_cloudSyncStatusLabel, 0, 0);
    gistGrid->addLayout(gistActions, 1, 0);

    layout->addWidget(profileBox);
    layout->addWidget(gistBox);
    layout->addWidget(discordBox);
    layout->addStretch();
    page->setObjectName("settingsScrollBody");
    scrollArea->setWidget(page);
    page->setAutoFillBackground(false);
    scrollArea->viewport()->setAutoFillBackground(false);
    return scrollArea;
}

QWidget* SettingsDialog::createPluginsTab() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(10);

    auto* headerLbl = new QLabel(tr("Управляйте Python-плагинами без перезапуска Melodia."), page);
    headerLbl->setObjectName("modalHintLabel");
    headerLbl->setWordWrap(true);

    auto* scrollArea = new QScrollArea(page);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setObjectName("settingsScroll");
    scrollArea->viewport()->setObjectName("settingsViewport");

    page->setObjectName("settingsScrollBody");
    page->setMaximumWidth(920);
    scrollArea->viewport()->setAutoFillBackground(false);
    m_pluginsListContainer = new QWidget(scrollArea);
    m_pluginsListContainer->setObjectName("settingsScrollBody");
    m_pluginsListContainer->setAutoFillBackground(false);
    auto* listVBox = new QVBoxLayout(m_pluginsListContainer);
    listVBox->setContentsMargins(2, 2, 2, 2);
    listVBox->setSpacing(8);
    scrollArea->setWidget(m_pluginsListContainer);

    populatePluginsContainer();

    auto* btnRow = new QHBoxLayout();
    auto* btnOpenFolder = new QPushButton(tr("Открыть папку плагинов"), page);
    btnOpenFolder->setCursor(Qt::PointingHandCursor);
    connect(btnOpenFolder, &QPushButton::clicked, this, []() {
        QDir().mkpath("plugins");
        QDesktopServices::openUrl(QUrl::fromLocalFile(QDir("plugins").absolutePath()));
    });

    auto* btnReload = new QPushButton(tr("Перезагрузить плагины"), page);
    btnReload->setCursor(Qt::PointingHandCursor);
    connect(btnReload, &QPushButton::clicked, this, [this]() {
        emit reloadPluginsRequested();
        populatePluginsContainer();
    });

    btnRow->addWidget(btnOpenFolder);
    btnRow->addWidget(btnReload);
    btnRow->addStretch();

    layout->addWidget(headerLbl);
    layout->addLayout(btnRow);
    layout->addWidget(scrollArea, 1);
    return page;
}

void SettingsDialog::populatePluginsContainer() {
    if (!m_pluginsListContainer || !m_pluginsListContainer->layout()) return;
    QLayout* lay = m_pluginsListContainer->layout();
    while (QLayoutItem* item = lay->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        delete item;
    }

    QDir().mkpath("plugins");
    QDir pluginDir("plugins");
    QStringList pyFiles = pluginDir.entryList({"*.py"}, QDir::Files, QDir::Name);

    int addedCount = 0;
    for (const QString& fname : pyFiles) {
        if (fname.startsWith("_")) continue;
        QString modName = fname.left(fname.length() - 3);
        bool isEnabled = !m_settings->disabledPlugins.contains(modName, Qt::CaseInsensitive);

        auto* card = new QWidget(m_pluginsListContainer);
        card->setObjectName("settingsPluginRow");
        auto* row = new QHBoxLayout(card);
        row->setContentsMargins(12, 8, 12, 8);

        auto* infoCol = new QVBoxLayout();
        auto* nameLbl = new QLabel(modName, card);
        nameLbl->setObjectName("settingsPluginName");
        nameLbl->setToolTip(fname);
        auto* descLbl = new QLabel(
            isEnabled
                ? tr("Обрабатывает события воспроизведения")
                : tr("Отключён при запуске"),
            card
        );
        descLbl->setObjectName("modalHintLabel");
        infoCol->addWidget(nameLbl);
        infoCol->addWidget(descLbl);

        auto* toggleChk = new QCheckBox(isEnabled ? tr("Вкл") : tr("Выкл"), card);
        toggleChk->setChecked(isEnabled);
        toggleChk->setAccessibleName(modName);
        toggleChk->setCursor(Qt::PointingHandCursor);

        connect(toggleChk, &QCheckBox::toggled, this, [this, modName, toggleChk, descLbl](bool checked) {
            toggleChk->setText(checked ? tr("Вкл") : tr("Выкл"));
            if (checked) {
                m_settings->disabledPlugins.removeAll(modName);
                descLbl->setText(tr("Обрабатывает события воспроизведения"));
            } else {
                if (!m_settings->disabledPlugins.contains(modName)) {
                    m_settings->disabledPlugins.append(modName);
                }
                descLbl->setText(tr("Отключён при запуске"));
            }
            emit pluginToggled(modName, checked);
        });

        row->addLayout(infoCol, 1);
        row->addWidget(toggleChk);
        lay->addWidget(card);
        addedCount++;
    }

    if (addedCount == 0) {
        auto* emptyLbl = new QLabel(tr("В папке plugins/ пока нет пользовательских .py файлов."), m_pluginsListContainer);
        emptyLbl->setObjectName("modalHintLabel");
        lay->addWidget(emptyLbl);
    }

    if (auto* vBox = qobject_cast<QVBoxLayout*>(lay)) {
        vBox->addStretch();
    }
}

void SettingsDialog::setCloudSyncStatusText(const QString& status, const QString& updatedGistId) {
    if (m_cloudSyncStatusLabel) {
        m_cloudSyncStatusLabel->setText(status);
    }
    if (!updatedGistId.isEmpty()) m_settings->githubGistId = updatedGistId;
}

void SettingsDialog::setAuthStatusText(const QString& status) {
    if (m_authStatusLabel) {
        m_authStatusLabel->setText(status);
        m_authStatusLabel->setVisible(!status.isEmpty());
    }
}

void SettingsDialog::syncResolutionComboFromSettings() {
    if (!m_resolutionCombo) return;
    m_resolutionCombo->blockSignals(true);
    while (m_resolutionCombo->count() > 5) {
        m_resolutionCombo->removeItem(m_resolutionCombo->count() - 1);
    }
    int matchedResIdx = -1;
    for (int i = 0; i < m_resolutionCombo->count(); ++i) {
        QSize sz = m_resolutionCombo->itemData(i).toSize();
        if (sz.width() == m_settings->windowWidth && sz.height() == m_settings->windowHeight) {
            matchedResIdx = i;
            break;
        }
    }
    if (matchedResIdx < 0) {
        m_resolutionCombo->addItem(
            tr("%1 × %2 (Пользовательский)").arg(m_settings->windowWidth).arg(m_settings->windowHeight),
            QSize(m_settings->windowWidth, m_settings->windowHeight)
        );
        matchedResIdx = m_resolutionCombo->count() - 1;
    }
    m_resolutionCombo->setCurrentIndex(matchedResIdx);
    m_resolutionCombo->blockSignals(false);
}

void SettingsDialog::setSoloistStatus(const QString& status, bool hasKey, bool busy, bool authorized) {
    m_soloistStatus->setText(status);
    m_soloistStatus->setProperty("authorized", authorized);
    m_soloistStatus->style()->unpolish(m_soloistStatus);
    m_soloistStatus->style()->polish(m_soloistStatus);
    m_soloistRemove->setVisible(hasKey);
    m_soloistRemove->setEnabled(!busy);
    m_soloistConnect->setEnabled(!busy);
    m_soloistConnect->setText(hasKey ? tr("Управление ключом") : tr("Подключить"));
}

bool SettingsDialog::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Wheel && qobject_cast<QSlider*>(watched)) {
        QWidget* p = qobject_cast<QWidget*>(watched)->parentWidget();
        while (p) {
            if (auto* sa = qobject_cast<QAbstractScrollArea*>(p)) {
                if (sa->viewport()) {
                    QCoreApplication::sendEvent(sa->viewport(), event);
                }
                return true;
            }
            p = p->parentWidget();
        }
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void SettingsDialog::animateClose() {
    if (m_windowOpacityDebounceTimer && m_windowOpacityDebounceTimer->isActive()) {
        m_windowOpacityDebounceTimer->stop();
        emit windowOpacityChanged(m_settings->windowOpacity);
    }
    if (m_appearanceDebounceTimer && m_appearanceDebounceTimer->isActive()) {
        m_appearanceDebounceTimer->stop();
        emit appearanceChanged();
    }
    emit closeSettingsRequested();
}
