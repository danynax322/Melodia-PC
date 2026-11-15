#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "SettingsDialog.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QTabBar>
#include <QFileDialog>
#include <QColorDialog>
#include <QInputDialog>
#include <QMessageBox>
#include <QSettings>
#include <QCoreApplication>
#include <QMouseEvent>
#include <QShowEvent>
#include <QPainter>
#include <QPainterPath>
#include <QDir>
#include <QFile>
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

bool SettingsDialog::isWindowsAutoStartEnabled() {
#ifdef _WIN32
    QSettings reg("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", QSettings::NativeFormat);
    return reg.contains("Melodia") && !reg.value("Melodia").toString().trimmed().isEmpty();
#else
    return false;
#endif
}

void SettingsDialog::setWindowsAutoStartEnabled(bool enabled) {
#ifdef _WIN32
    QSettings reg("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run", QSettings::NativeFormat);
    if (enabled) {
        QString exePath = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        reg.setValue("Melodia", QString("\"%1\" --minimized").arg(exePath));
    } else {
        reg.remove("Melodia");
    }
    reg.sync();
#else
    Q_UNUSED(enabled);
#endif
}

SettingsDialog::SettingsDialog(
    AppSettings* settings,
    const QStringList& availableFonts,
    QWidget* parent,
    int initialTab
) : QDialog(parent), m_settings(settings) {
    if (m_settings->eqBandsDb.size() != 10) {
        m_settings->eqBandsDb = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    }

    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setModal(true);
    resize(880, 710);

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
    }
}

void SettingsDialog::setupUi(const QStringList& availableFonts, int initialTab) {
    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(18, 18, 18, 18);

    m_card = new QWidget(this);
    m_card->setObjectName("settingsModalCard");

    m_cardOpacity = new QGraphicsOpacityEffect(m_card);
    m_cardOpacity->setOpacity(0.0);
    m_card->setGraphicsEffect(m_cardOpacity);

    auto* cardLayout = new QVBoxLayout(m_card);
    cardLayout->setContentsMargins(24, 18, 24, 18);
    cardLayout->setSpacing(12);

    auto* headerLayout = new QHBoxLayout();
    auto* titleLabel = new QLabel("◈ Настройки Melodia (Мелодия) v3.1", m_card);
    titleLabel->setObjectName("modalTitleLabel");
    auto* closeBtn = new QPushButton("✕", m_card);
    closeBtn->setFixedSize(32, 32);
    closeBtn->setObjectName("modalCloseBtn");
    closeBtn->setCursor(Qt::PointingHandCursor);
    connect(closeBtn, &QPushButton::clicked, this, &SettingsDialog::animateClose);

    headerLayout->addWidget(titleLabel);
    headerLayout->addStretch();
    headerLayout->addWidget(closeBtn);

    m_tabs = new QTabWidget(m_card);
    m_tabs->setObjectName("settingsTabs");
    m_tabs->setUsesScrollButtons(false);
    if (m_tabs->tabBar()) {
        m_tabs->tabBar()->setUsesScrollButtons(false);
        m_tabs->tabBar()->setExpanding(false);
    }

    m_tabs->addTab(createAppearanceTab(availableFonts), "🎨 Оформление");
    m_tabs->addTab(createAudioEqTab(), "🎚 Эквалайзер");
    m_tabs->addTab(createAccountsTab(), "🔑 Источники");
    m_tabs->addTab(createIntegrationsTab(), "👤 Профиль и Discord");

    if (initialTab >= 0 && initialTab < m_tabs->count()) {
        m_tabs->setCurrentIndex(initialTab);
    }

    auto* footerLayout = new QHBoxLayout();
    auto* aboutBtn = new QPushButton("О программе", m_card);
    aboutBtn->setIcon(QIcon("assets/icons/info.svg"));
    aboutBtn->setCursor(Qt::PointingHandCursor);
    connect(aboutBtn, &QPushButton::clicked, this, [this]() {
        QMessageBox::information(
            this,
            "О программе — Melodia (Мелодия) v3.1",
            "Melodia (Мелодия) v3.1\n"
            "Гибридный десктопный аудиоплеер для Windows 11 x64\n\n"
            "• Интерфейс: C++20 / Qt 6 (Frameless Glass UI)\n"
            "• Аудио-движок: Rust (rodio + symphonia + 10-band EQ)\n"
            "• Сервисы: Python 3 (Яндекс Музыка, Spotify, Моя волна, Discord RPC, Плагины)"
        );
    });

    auto* hintLabel = new QLabel("Изменения тем, разрешения и эквалайзера применяются мгновенно", m_card);
    hintLabel->setObjectName("modalHintLabel");
    auto* doneBtn = new QPushButton("Готово", m_card);
    doneBtn->setObjectName("accentPrimaryBtn");
    doneBtn->setMinimumWidth(110);
    doneBtn->setCursor(Qt::PointingHandCursor);
    connect(doneBtn, &QPushButton::clicked, this, &SettingsDialog::animateClose);

    footerLayout->addWidget(aboutBtn);
    footerLayout->addSpacing(8);
    footerLayout->addWidget(hintLabel);
    footerLayout->addStretch();
    footerLayout->addWidget(doneBtn);

    cardLayout->addLayout(headerLayout);
    cardLayout->addWidget(m_tabs, 1);
    cardLayout->addLayout(footerLayout);
    outerLayout->addWidget(m_card);
}

QWidget* SettingsDialog::createAppearanceTab(const QStringList& availableFonts) {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(10);

    auto* presetBox = new QGroupBox("Пресеты тем Melodia + Импорт / Экспорт JSON", page);
    auto* presetLayout = new QHBoxLayout(presetBox);
    presetLayout->setSpacing(8);

    struct ThemePreset {
        QString name;
        QString bg;
        QString tx;
        QString ac;
    };
    const QList<ThemePreset> melodiaPresets = {
        {"🌸 Сакура", "#1a1326", "#f3eaff", "#ff8fb1"},
        {"🌊 Море",   "#0e1b24", "#e6f4f7", "#5fd0c4"},
        {"💜 Лаванда","#ece8f7", "#23203a", "#6a4de0"},
        {"⚡ Неон",   "#0b0c10", "#e6edf3", "#00f2fe"}
    };

    for (const auto& pr : melodiaPresets) {
        auto* btn = new QPushButton(pr.name, presetBox);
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

    auto* exportThemeBtn = new QPushButton("📤 Экспорт JSON", presetBox);
    exportThemeBtn->setCursor(Qt::PointingHandCursor);
    connect(exportThemeBtn, &QPushButton::clicked, this, &SettingsDialog::exportThemeToJson);

    auto* importThemeBtn = new QPushButton("📥 Импорт JSON", presetBox);
    importThemeBtn->setCursor(Qt::PointingHandCursor);
    connect(importThemeBtn, &QPushButton::clicked, this, &SettingsDialog::importThemeFromJson);

    presetLayout->addStretch();
    presetLayout->addWidget(exportThemeBtn);
    presetLayout->addWidget(importThemeBtn);

    auto* colorBox = new QGroupBox("Цветовая палитра (Акцент и Фон с авто-контрастом WCAG 2.1)", page);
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
        sw->setToolTip("Акцент: " + hex);
        connect(sw, &QPushButton::clicked, this, [this, hex]() {
            m_settings->accentColor = QColor(hex);
            updateSwatchSelection();
            emit appearanceChanged();
        });
        m_accentSwatchButtons.append(sw);
        acRow->addWidget(sw);
    }

    auto* customAcBtn = new QPushButton("🎨 Свой...", colorBox);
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
        sw->setToolTip("Фон: " + hex);
        connect(sw, &QPushButton::clicked, this, [this, hex]() {
            m_settings->bgColor = QColor(hex);
            double lum = 0.2126 * m_settings->bgColor.redF() +
                         0.7152 * m_settings->bgColor.greenF() +
                         0.0722 * m_settings->bgColor.blueF();
            m_settings->textColor = (lum > 0.5) ? QColor("#23203a") : QColor("#f3eaff");
            updateSwatchSelection();
            emit appearanceChanged();
        });
        m_bgSwatchButtons.append(sw);
        bgRow->addWidget(sw);
    }

    auto* customBgBtn = new QPushButton("🎨 Фон...", colorBox);
    customBgBtn->setCursor(Qt::PointingHandCursor);
    connect(customBgBtn, &QPushButton::clicked, this, [this]() {
        QColor c = QColorDialog::getColor(m_settings->bgColor, this, "Выберите цвет фона");
        if (c.isValid()) {
            m_settings->bgColor = c;
            double lum = 0.2126 * c.redF() + 0.7152 * c.greenF() + 0.0722 * c.blueF();
            m_settings->textColor = (lum > 0.5) ? QColor("#23203a") : QColor("#f3eaff");
            updateSwatchSelection();
            emit appearanceChanged();
        }
    });
    bgRow->addWidget(customBgBtn);
    bgRow->addStretch();

    colorGrid->addWidget(new QLabel("Акцент (--ac):", colorBox), 0, 0);
    colorGrid->addLayout(acRow, 0, 1);
    colorGrid->addWidget(new QLabel("Фон (--bg):", colorBox), 1, 0);
    colorGrid->addLayout(bgRow, 1, 1);

    auto* glassBox = new QGroupBox("Стеклянные панели, Свечение (Glow), Обои и Типографика", page);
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

    m_transparentBgCheck = new QCheckBox("Полностью прозрачный фон окна (виден рабочий стол)", glassBox);
    m_transparentBgCheck->setChecked(m_settings->transparentWindowBg);
    connect(m_transparentBgCheck, &QCheckBox::toggled, this, [this](bool checked) {
        m_settings->transparentWindowBg = checked;
        emit appearanceChanged();
    });

    m_resolutionCombo = new QComboBox(glassBox);
    m_resolutionCombo->addItem("1280 × 720 (HD)", QSize(1280, 720));
    m_resolutionCombo->addItem("1372 × 757 (Компактный)", QSize(1372, 757));
    m_resolutionCombo->addItem("1440 × 900 (WXGA+)", QSize(1440, 900));
    m_resolutionCombo->addItem("1600 × 900 (HD+)", QSize(1600, 900));
    int matchedResIdx = 1;
    for (int i = 0; i < m_resolutionCombo->count(); ++i) {
        QSize sz = m_resolutionCombo->itemData(i).toSize();
        if (sz.width() == m_settings->windowWidth && sz.height() == m_settings->windowHeight) {
            matchedResIdx = i;
            break;
        }
    }
    m_resolutionCombo->setCurrentIndex(matchedResIdx);
    connect(m_resolutionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        QSize sz = m_resolutionCombo->itemData(idx).toSize();
        if (sz.isValid()) {
            m_settings->windowWidth = sz.width();
            m_settings->windowHeight = sz.height();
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

    m_fontCombo = new QComboBox(glassBox);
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

    m_fontSizeCombo = new QComboBox(glassBox);
    m_fontSizeCombo->addItem("Малый (9 pt)", 0);
    m_fontSizeCombo->addItem("Средний (10 pt)", 1);
    m_fontSizeCombo->addItem("Крупный (11 pt)", 2);
    m_fontSizeCombo->setCurrentIndex(qBound(0, m_settings->fontSizeMode, 2));
    connect(m_fontSizeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_settings->fontSizeMode = qBound(0, idx, 2);
        emit appearanceChanged();
    });

    m_wallpaperEdit = new QLineEdit(m_settings->wallpaperPath, glassBox);
    auto* browseWpBtn = new QPushButton("Выбрать...", glassBox);
    auto* clearWpBtn = new QPushButton("Сбросить", glassBox);

    connect(browseWpBtn, &QPushButton::clicked, this, [this]() {
        QString file = QFileDialog::getOpenFileName(
            this, "Выберите фоновые обои", "", "Images (*.png *.jpg *.jpeg *.webp)"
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

    glassGrid->addWidget(new QLabel("Непрозрачность панелей (--op):", glassBox), 0, 0);
    glassGrid->addWidget(m_panelOpacitySlider, 0, 1, 1, 2);
    glassGrid->addWidget(m_panelOpacityValLabel, 0, 3);

    glassGrid->addWidget(new QLabel("Скругление углов (--r):", glassBox), 1, 0);
    glassGrid->addWidget(m_radiusSlider, 1, 1, 1, 2);
    glassGrid->addWidget(m_radiusValLabel, 1, 3);

    glassGrid->addWidget(new QLabel("Затемнение обоев (--dim):", glassBox), 2, 0);
    glassGrid->addWidget(m_vignetteSlider, 2, 1, 1, 2);
    glassGrid->addWidget(m_vignetteValLabel, 2, 3);

    glassGrid->addWidget(new QLabel("Непрозрачность фона окна:", glassBox), 3, 0);
    glassGrid->addWidget(m_opacitySlider, 3, 1, 1, 2);
    glassGrid->addWidget(m_opacityValLabel, 3, 3);

    glassGrid->addWidget(new QLabel("Режим стекла:", glassBox), 4, 0);
    glassGrid->addWidget(m_transparentBgCheck, 4, 1, 1, 3);

    glassGrid->addWidget(new QLabel("Разрешение окна:", glassBox), 5, 0);
    glassGrid->addWidget(m_resolutionCombo, 5, 1, 1, 3);

    glassGrid->addWidget(new QLabel("Свечение акцента (--glow):", glassBox), 6, 0);
    glassGrid->addWidget(m_glowSlider, 6, 1, 1, 2);
    glassGrid->addWidget(m_glowValLabel, 6, 3);

    glassGrid->addWidget(new QLabel("Контур панелей (--border):", glassBox), 7, 0);
    glassGrid->addWidget(m_borderSlider, 7, 1, 1, 2);
    glassGrid->addWidget(m_borderValLabel, 7, 3);

    glassGrid->addWidget(new QLabel("Гарнитура и размер шрифта:", glassBox), 8, 0);
    glassGrid->addWidget(m_fontCombo, 8, 1);
    glassGrid->addWidget(m_fontSizeCombo, 8, 2, 1, 2);

    glassGrid->addWidget(new QLabel("Картинка обоев:", glassBox), 9, 0);
    glassGrid->addWidget(m_wallpaperEdit, 9, 1);
    glassGrid->addWidget(browseWpBtn, 9, 2);
    glassGrid->addWidget(clearWpBtn, 9, 3);

    layout->addWidget(presetBox);
    layout->addWidget(colorBox);
    layout->addWidget(glassBox);
    layout->addStretch();

    updateSwatchSelection();
    return page;
}

void SettingsDialog::exportThemeToJson() {
    QString filePath = QFileDialog::getSaveFileName(
        this, "Экспортировать тему Melodia в JSON", "melodia_theme.json", "JSON Theme (*.json)"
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
        this, "Импортировать тему Melodia из JSON", "", "JSON Theme (*.json)"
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
    if (m_glowSlider) m_glowSlider->setValue(m_settings->glowIntensity);
    if (m_borderSlider) m_borderSlider->setValue(m_settings->borderOpacity);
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
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(12);

    auto* presetBox = new QGroupBox("Пресеты эквалайзера (13 студийных + сохранение своих пресетов)", page);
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

    auto* gridPresets = new QGridLayout();
    gridPresets->setSpacing(6);

    for (int i = 0; i < builtInPresets.size(); ++i) {
        const auto& p = builtInPresets[i];
        auto* btn = new QPushButton(p.name, presetBox);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, p]() {
            applyEqPresetVector(p.name, p.bands);
        });
        gridPresets->addWidget(btn, i / 7, i % 7);
    }
    presetMainLayout->addLayout(gridPresets);

    auto* customRow = new QHBoxLayout();
    m_customPresetsCombo = new QComboBox(presetBox);
    m_customPresetsCombo->setMinimumWidth(220);
    rebuildEqPresetButtons();

    auto* btnApplyCustom = new QPushButton("Применить свой пресет", presetBox);
    btnApplyCustom->setCursor(Qt::PointingHandCursor);
    connect(btnApplyCustom, &QPushButton::clicked, this, [this]() {
        QString key = m_customPresetsCombo->currentData().toString();
        if (m_settings->customEqPresets.contains(key)) {
            applyEqPresetVector(key, m_settings->customEqPresets[key]);
        }
    });

    auto* btnSaveCustom = new QPushButton("💾 Сохранить свой пресет...", presetBox);
    btnSaveCustom->setObjectName("accentPrimaryBtn");
    btnSaveCustom->setCursor(Qt::PointingHandCursor);
    connect(btnSaveCustom, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        QString name = QInputDialog::getText(
            this, "Сохранить пресет эквалайзера", "Название вашего пресета:", QLineEdit::Normal, "Мой звук", &ok
        );
        if (ok && !name.trimmed().isEmpty()) {
            QString clean = name.trimmed();
            m_settings->customEqPresets[clean] = m_settings->eqBandsDb;
            m_settings->eqPresetName = clean;
            rebuildEqPresetButtons();
            emit eq10BandChanged();
        }
    });

    customRow->addWidget(new QLabel("Мои пресеты:", presetBox));
    customRow->addWidget(m_customPresetsCombo, 1);
    customRow->addWidget(btnApplyCustom);
    customRow->addWidget(btnSaveCustom);
    presetMainLayout->addLayout(customRow);

    auto* bandsBox = new QGroupBox("Полосы частот, дБ (-12 .. +12 dB) — Rust DSP Engine", page);
    auto* bandsVLayout = new QVBoxLayout(bandsBox);

    auto* bandsHLayout = new QHBoxLayout();
    bandsHLayout->setSpacing(10);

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
        valLbl->setMinimumWidth(34);

        auto* slider = new QSlider(Qt::Vertical, bandsBox);
        slider->setRange(-12, 12);
        slider->setValue(initVal);
        slider->setFixedHeight(140);
        slider->setCursor(Qt::PointingHandCursor);

        auto* freqLbl = new QLabel(freqLabels[i], bandsBox);
        freqLbl->setAlignment(Qt::AlignCenter);
        freqLbl->setStyleSheet("font-size: 11px; font-weight: 700;");

        connect(slider, &QSlider::valueChanged, this, [this, i, valLbl](int v) {
            if (i < m_settings->eqBandsDb.size()) {
                m_settings->eqBandsDb[i] = v;
            }
            valLbl->setText((v > 0 ? "+" : "") + QString::number(v));
            emit eq10BandChanged();
        });

        m_eqBandSliders.append(slider);
        m_eqBandValueLabels.append(valLbl);

        col->addWidget(valLbl);
        col->addWidget(slider, 0, Qt::AlignHCenter);
        col->addWidget(freqLbl);
        bandsHLayout->addLayout(col);
    }

    bandsVLayout->addLayout(bandsHLayout);

    auto* preampRow = new QHBoxLayout();
    m_preampSlider = new QSlider(Qt::Horizontal, bandsBox);
    m_preampSlider->setRange(-12, 12);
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

    preampRow->addWidget(new QLabel("Предусиление (Preamp):", bandsBox));
    preampRow->addWidget(m_preampSlider, 1);
    preampRow->addWidget(m_preampValueLabel);
    bandsVLayout->addSpacing(6);
    bandsVLayout->addLayout(preampRow);

    layout->addWidget(presetBox);
    layout->addWidget(bandsBox);
    layout->addStretch();
    return page;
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
    if (m_settings->customEqPresets.isEmpty()) {
        m_customPresetsCombo->addItem("Нет сохранённых пресетов", "");
        return;
    }
    for (auto it = m_settings->customEqPresets.constBegin(); it != m_settings->customEqPresets.constEnd(); ++it) {
        m_customPresetsCombo->addItem("⭐ " + it.key(), it.key());
    }
}

QWidget* SettingsDialog::createAccountsTab() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(12);

    m_authStatusLabel = new QLabel(
        "✅ Локальный стрим-мост Melodia (127.0.0.1) активен: подключите Яндекс Музыку или используйте публичный режим Spotify.", page
    );
    m_authStatusLabel->setWordWrap(true);
    m_authStatusLabel->setObjectName("authStatusBanner");

    auto* ymBox = new QGroupBox("Яндекс Музыка (Прямой поток MP3 320 kbps / Моя волна / Мне нравится)", page);
    auto* ymLayout = new QVBoxLayout(ymBox);

    auto* ymHelp = new QLabel(
        "1. Нажмите «Открыть окно входа Яндекс OAuth» и авторизуйтесь.\n"
        "2. Скопируйте адресную строку с токеном (или сам токен) в поле ниже и нажмите «Подключить».",
        ymBox
    );
    ymHelp->setWordWrap(true);

    m_yandexTokenEdit = new QLineEdit(m_settings->yandexToken, ymBox);
    m_yandexTokenEdit->setPlaceholderText("Вставьте OAuth-токен или ссылку #access_token=...");
    m_yandexTokenEdit->setEchoMode(QLineEdit::Password);

    auto* ymBtnRow = new QHBoxLayout();
    auto* ymBrowserBtn = new QPushButton("🌐 1. Открыть окно входа Яндекс OAuth", ymBox);
    auto* ymConnectBtn = new QPushButton("🔑 2. Подключить аккаунт Яндекс", ymBox);
    ymConnectBtn->setObjectName("accentPrimaryBtn");

    connect(ymBrowserBtn, &QPushButton::clicked, this, &SettingsDialog::yandexBrowserLoginRequested);
    connect(ymConnectBtn, &QPushButton::clicked, this, [this]() {
        m_settings->yandexToken = m_yandexTokenEdit->text().trimmed();
        emit yandexAuthRequested(m_settings->yandexToken);
    });

    ymBtnRow->addWidget(ymBrowserBtn);
    ymBtnRow->addWidget(ymConnectBtn);
    ymLayout->addWidget(ymHelp);
    ymLayout->addWidget(m_yandexTokenEdit);
    ymLayout->addLayout(ymBtnRow);

    auto* spBox = new QGroupBox("Spotify Direct (Синхронизация медиатеки OAuth + Кросс-стриминг MP3)", page);
    auto* spLayout = new QGridLayout(spBox);

    m_spotifyIdEdit = new QLineEdit(m_settings->spotifyClientId, spBox);
    m_spotifyIdEdit->setPlaceholderText("Spotify Client ID");

    m_spotifySecretEdit = new QLineEdit(m_settings->spotifyClientSecret, spBox);
    m_spotifySecretEdit->setPlaceholderText("Spotify Client Secret");
    m_spotifySecretEdit->setEchoMode(QLineEdit::Password);

    auto* spConnectBtn = new QPushButton("🚀 Войти в Spotify в 1 клик (127.0.0.1:8888)", spBox);
    spConnectBtn->setObjectName("accentPrimaryBtn");

    connect(spConnectBtn, &QPushButton::clicked, this, [this]() {
        m_settings->spotifyClientId = m_spotifyIdEdit->text().trimmed();
        m_settings->spotifyClientSecret = m_spotifySecretEdit->text().trimmed();
        emit spotifyAuthRequested(m_settings->spotifyClientId, m_settings->spotifyClientSecret);
    });

    spLayout->addWidget(new QLabel("Client ID:", spBox), 0, 0);
    spLayout->addWidget(m_spotifyIdEdit, 0, 1);
    spLayout->addWidget(new QLabel("Client Secret:", spBox), 1, 0);
    spLayout->addWidget(m_spotifySecretEdit, 1, 1);
    spLayout->addWidget(spConnectBtn, 2, 0, 1, 2);

    layout->addWidget(m_authStatusLabel);
    layout->addWidget(ymBox);
    layout->addWidget(spBox);
    layout->addStretch();
    return page;
}

QWidget* SettingsDialog::createIntegrationsTab() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setSpacing(12);

    auto* profileBox = new QGroupBox("Профиль слушателя (отображается в шапке плеера и транслируется в Discord RPC)", page);
    auto* profileLayout = new QHBoxLayout(profileBox);
    profileLayout->setSpacing(16);

    m_avatarPreviewLabel = new QLabel(profileBox);
    m_avatarPreviewLabel->setFixedSize(68, 68);
    m_avatarPreviewLabel->setPixmap(
        createCircularAvatarPixmap(m_settings->userAvatarPath, 68, m_settings->accentColor)
    );

    auto* formGrid = new QGridLayout();
    m_nicknameEdit = new QLineEdit(m_settings->userNickname, profileBox);
    m_nicknameEdit->setPlaceholderText("Ваш никнейм (например, CyberListener)");

    m_statusTextEdit = new QLineEdit(m_settings->userStatusText, profileBox);
    m_statusTextEdit->setPlaceholderText("Ваша подпись / статус для Discord Rich Presence...");

    auto* btnChooseAvatar = new QPushButton("🖼 Выбрать аватар (Авто-обрезка в круг)...", profileBox);
    btnChooseAvatar->setCursor(Qt::PointingHandCursor);
    connect(btnChooseAvatar, &QPushButton::clicked, this, [this]() {
        QString file = QFileDialog::getOpenFileName(
            this, "Выберите изображение аватара", "", "Images (*.png *.jpg *.jpeg *.webp)"
        );
        if (!file.isEmpty()) {
            QDir().mkpath("config");
            QString savedCirclePath = "config/user_avatar_circle.png";
            QPixmap circlePx = createCircularAvatarPixmap(file, 128, m_settings->accentColor);
            circlePx.save(savedCirclePath, "PNG");

            m_settings->userAvatarPath = savedCirclePath;
            m_avatarPreviewLabel->setPixmap(
                createCircularAvatarPixmap(savedCirclePath, 68, m_settings->accentColor)
            );
            emit userProfileChanged();
        }
    });

    auto* btnSaveProfile = new QPushButton("Применить профиль", profileBox);
    btnSaveProfile->setObjectName("accentPrimaryBtn");
    btnSaveProfile->setCursor(Qt::PointingHandCursor);
    connect(btnSaveProfile, &QPushButton::clicked, this, [this]() {
        m_settings->userNickname = m_nicknameEdit->text().trimmed();
        m_settings->userStatusText = m_statusTextEdit->text().trimmed();
        emit userProfileChanged();
        emit discordConfigChanged(m_settings->discordRpcEnabled, m_settings->discordClientId);
    });

    formGrid->addWidget(new QLabel("Никнейм:", profileBox), 0, 0);
    formGrid->addWidget(m_nicknameEdit, 0, 1);
    formGrid->addWidget(new QLabel("Статус / Подпись:", profileBox), 1, 0);
    formGrid->addWidget(m_statusTextEdit, 1, 1);
    formGrid->addWidget(btnChooseAvatar, 2, 0);
    formGrid->addWidget(btnSaveProfile, 2, 1);

    profileLayout->addWidget(m_avatarPreviewLabel);
    profileLayout->addLayout(formGrid, 1);

    auto* discordBox = new QGroupBox("Подключение к Discord Rich Presence", page);
    auto* discordLayout = new QGridLayout(discordBox);

    m_discordEnableCheck = new QCheckBox("Отображать текущий трек, ваш никнейм и таймер в профиле Discord", discordBox);
    m_discordEnableCheck->setChecked(m_settings->discordRpcEnabled);

    m_discordIdEdit = new QLineEdit(m_settings->discordClientId, discordBox);
    m_discordIdEdit->setPlaceholderText("Discord Application Client ID");

    auto* applyDiscordBtn = new QPushButton("Сохранить и перезапустить Discord RPC", discordBox);
    applyDiscordBtn->setObjectName("accentPrimaryBtn");
    connect(applyDiscordBtn, &QPushButton::clicked, this, [this]() {
        m_settings->userNickname = m_nicknameEdit->text().trimmed();
        m_settings->userStatusText = m_statusTextEdit->text().trimmed();
        m_settings->discordRpcEnabled = m_discordEnableCheck->isChecked();
        m_settings->discordClientId = m_discordIdEdit->text().trimmed();
        emit userProfileChanged();
        emit discordConfigChanged(m_settings->discordRpcEnabled, m_settings->discordClientId);
    });

    discordLayout->addWidget(m_discordEnableCheck, 0, 0, 1, 2);
    discordLayout->addWidget(new QLabel("Application ID:", discordBox), 1, 0);
    discordLayout->addWidget(m_discordIdEdit, 1, 1);
    discordLayout->addWidget(applyDiscordBtn, 2, 0, 1, 2);

    auto* trayBox = new QGroupBox("Автозапуск, системный трей Windows 11 и плагины (plugins/)", page);
    auto* trayLayout = new QVBoxLayout(trayBox);

    bool regAutoStart = isWindowsAutoStartEnabled();
    m_settings->autoStartWindows = regAutoStart;
    m_autoStartCheck = new QCheckBox("Запускать Melodia при старте Windows", trayBox);
    m_autoStartCheck->setChecked(regAutoStart);
    connect(m_autoStartCheck, &QCheckBox::toggled, this, [this](bool v) {
        m_settings->autoStartWindows = v;
        setWindowsAutoStartEnabled(v);
    });

    m_closeToTrayCheck = new QCheckBox("Сворачивать Melodia в системный трей при нажатии на кнопку закрытия", trayBox);
    m_closeToTrayCheck->setChecked(m_settings->closeToTray);
    connect(m_closeToTrayCheck, &QCheckBox::toggled, this, [this](bool v) { m_settings->closeToTray = v; });

    m_trayNotifyCheck = new QCheckBox("Показывать системные уведомления при переключении трека", trayBox);
    m_trayNotifyCheck->setChecked(m_settings->trayNotifications);
    connect(m_trayNotifyCheck, &QCheckBox::toggled, this, [this](bool v) { m_settings->trayNotifications = v; });

    auto* pluginRow = new QHBoxLayout();
    auto* pluginHint = new QLabel("Папка плагинов: plugins/*.py (безопасная изоляция ошибок)", trayBox);
    auto* btnReloadPlugins = new QPushButton("Перезагрузить плагины", trayBox);
    btnReloadPlugins->setCursor(Qt::PointingHandCursor);
    connect(btnReloadPlugins, &QPushButton::clicked, this, &SettingsDialog::reloadPluginsRequested);
    pluginRow->addWidget(pluginHint, 1);
    pluginRow->addWidget(btnReloadPlugins);

    trayLayout->addWidget(m_autoStartCheck);
    trayLayout->addWidget(m_closeToTrayCheck);
    trayLayout->addWidget(m_trayNotifyCheck);
    trayLayout->addLayout(pluginRow);

    layout->addWidget(profileBox);
    layout->addWidget(discordBox);
    layout->addWidget(trayBox);
    layout->addStretch();
    return page;
}

void SettingsDialog::setAuthStatusText(const QString& status) {
    if (m_authStatusLabel) {
        m_authStatusLabel->setText(status);
    }
}

void SettingsDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (!m_card || !m_cardOpacity) return;

    auto* group = new QParallelAnimationGroup(this);

    auto* fade = new QPropertyAnimation(m_cardOpacity, "opacity", group);
    fade->setDuration(240);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);

    QRect endGeom = m_card->geometry();
    QRect startGeom = endGeom.translated(0, 18);
    auto* slide = new QPropertyAnimation(m_card, "geometry", group);
    slide->setDuration(260);
    slide->setStartValue(startGeom);
    slide->setEndValue(endGeom);
    slide->setEasingCurve(QEasingCurve::OutCubic);

    group->addAnimation(fade);
    group->addAnimation(slide);
    group->start(QAbstractAnimation::DeleteWhenStopped);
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

    if (m_closingAnimated || !m_card || !m_cardOpacity) {
        accept();
        return;
    }
    m_closingAnimated = true;

    auto* group = new QParallelAnimationGroup(this);

    auto* fade = new QPropertyAnimation(m_cardOpacity, "opacity", group);
    fade->setDuration(180);
    fade->setStartValue(m_cardOpacity->opacity());
    fade->setEndValue(0.0);
    fade->setEasingCurve(QEasingCurve::InCubic);

    QRect startGeom = m_card->geometry();
    QRect endGeom = startGeom.translated(0, 14);
    auto* slide = new QPropertyAnimation(m_card, "geometry", group);
    slide->setDuration(180);
    slide->setStartValue(startGeom);
    slide->setEndValue(endGeom);
    slide->setEasingCurve(QEasingCurve::InCubic);

    group->addAnimation(fade);
    group->addAnimation(slide);
    connect(group, &QParallelAnimationGroup::finished, this, &QDialog::accept);
    group->start(QAbstractAnimation::DeleteWhenStopped);
}

void SettingsDialog::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_dragPos = event->globalPosition().toPoint() - frameGeometry().topLeft();
        event->accept();
    }
}

void SettingsDialog::mouseMoveEvent(QMouseEvent* event) {
    if (event->buttons() & Qt::LeftButton) {
        move(event->globalPosition().toPoint() - m_dragPos);
        event->accept();
    }
}
