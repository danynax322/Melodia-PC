#include "Onboarding.h"
#include "ModalPanel.h"
#include "AvatarCrop.h"
#include "AppTranslator.h"
#include "SettingsDialog.h"

#include <QApplication>
#include <QButtonGroup>
#include <QGuiApplication>
#include <QCursor>
#include <QIcon>
#include <QMouseEvent>
#include <QPainter>
#include <QParallelAnimationGroup>
#include <QScreen>
#include <QScrollArea>
#include <QSequentialAnimationGroup>
#include <QShowEvent>
#include <QStyle>
#include <QSvgRenderer>
#include <QWindow>
#include <QDir>
#include <QFileDialog>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {
auto preferences() { return QSettings("Melodia", "Melodia"); }

QString askSecret(QWidget* parent, const QString& title, const QString& hint) {
    return ModalPanel::getText(parent, title, hint, QLineEdit::Password).trimmed();
}
}

Onboarding::Onboarding(const QString& nickname, const QString& avatarPath, QWidget* parent)
    : QDialog(parent), m_avatarPath(avatarPath) {
    setObjectName("melodiaOnboarding");
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setModal(true);
    const auto* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QSize available = screen ? screen->availableGeometry().size() - QSize(16, 16) : QSize(1280, 720);
    resize(QSize(1280, 720).boundedTo(available));
    const auto language = AppTranslator::preference();
    m_english = language == "en" || (language == "system" && QLocale::system().language() != QLocale::Russian);

    auto* frame = new QWidget(this);
    frame->setObjectName("onboardingFrame");
    frame->setAttribute(Qt::WA_StyledBackground);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(frame);
    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(24, 16, 24, 18);
    layout->setSpacing(8);

    auto* header = new QHBoxLayout;
    auto* dragArea = new QPushButton("Melodia", frame);
    dragArea->setObjectName("brandHeaderLabel");
    dragArea->setFlat(true);
    connect(dragArea, &QPushButton::pressed, this, [this] {
        if (windowHandle()) windowHandle()->startSystemMove();
    });
    header->addWidget(dragArea);
    header->addStretch();
    m_restore = new QPushButton(frame);
    header->addWidget(m_restore);
    connect(m_restore, &QPushButton::clicked, this, &Onboarding::restoreProfile);
    m_minimize = new QPushButton(QIcon("assets/icons/minimize.svg"), {}, frame);
    m_close = new QPushButton(QIcon("assets/icons/close.svg"), {}, frame);
    for (auto* button : {m_minimize, m_close}) {
        button->setObjectName("winCtrlBtn");
        button->setFixedSize(38, 34);
        header->addWidget(button);
    }
    connect(m_minimize, &QPushButton::clicked, this, &QWidget::showMinimized);
    connect(m_close, &QPushButton::clicked, this, &QDialog::reject);
    layout->addLayout(header);

    m_pages = new QStackedWidget(frame);
    layout->addWidget(m_pages, 1);
    for (int step = 0; step < 3; ++step) {
        auto* scroll = new QScrollArea(m_pages);
        scroll->setObjectName("onboardingScroll");
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        auto* body = new QWidget;
        body->setObjectName("onboardingBody");
        auto* section = new QVBoxLayout(body);
        section->setContentsMargins(6, 6, 6, 6);
        section->addStretch();
        auto* page = new QWidget(body);
        page->setMaximumWidth(810);
        page->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        auto* content = new QVBoxLayout(page);
        content->setContentsMargins(0, 0, 0, 0);
        content->setSpacing(step == 2 ? 9 : 14);
        section->addWidget(page);
        section->setAlignment(page, Qt::AlignHCenter);
        section->addStretch();
        scroll->setWidget(body);
        scroll->viewport()->setObjectName("onboardingViewport");
        body->setAutoFillBackground(false);
        scroll->viewport()->setAutoFillBackground(false);

        if (step == 0) {
            auto* logo = new QLabel(page);
            const int side = qBound(128, available.height() / 4, 230);
            QSvgRenderer renderer(QStringLiteral("assets/app_icon.svg"));
            if (renderer.elementExists("waves")) {
                const auto bounds = renderer.boundsOnElement("waves");
                const auto size = QSize(side, qRound(side * bounds.height() / bounds.width()));
                QPixmap image(size * devicePixelRatioF());
                image.setDevicePixelRatio(devicePixelRatioF());
                image.fill(Qt::transparent);
                QPainter painter(&image);
                renderer.render(&painter, "waves", QRectF(QPointF(), QSizeF(size)));
                painter.end();
                logo->setPixmap(image);
            }
            logo->setContentsMargins(0, 0, 0, 18);
            content->addWidget(logo, 0, Qt::AlignHCenter);
            m_stageElements[0].append(logo);
        }

        m_titles[step] = new QLabel(page);
        m_titles[step]->setObjectName("onboardingTitle");
        m_titles[step]->setAlignment(Qt::AlignCenter);
        m_titles[step]->setWordWrap(true);
        content->addWidget(m_titles[step]);
        m_captions[step] = new QLabel(page);
        m_captions[step]->setObjectName("onboardingCaption");
        m_captions[step]->setAlignment(Qt::AlignCenter);
        m_captions[step]->setWordWrap(true);
        content->addWidget(m_captions[step]);
        m_stageElements[step].append(m_titles[step]);
        m_stageElements[step].append(m_captions[step]);

        if (step == 0) {
            auto* languages = new QWidget(page);
            auto* choices = new QHBoxLayout(languages);
            choices->setContentsMargins(0, 8, 0, 0);
            auto* group = new QButtonGroup(languages);
            choices->addStretch();
            for (int i = 0; i < 2; ++i) {
                auto* button = new QPushButton(i == 0 ? "Русский" : "English", languages);
                m_language[i] = button;
                button->setObjectName("onboardingLanguage");
                button->setCheckable(true);
                button->setMinimumSize(136, 42);
                group->addButton(button, i);
                choices->addWidget(button);
            }
            choices->addStretch();
            connect(group, &QButtonGroup::idClicked, this, [this](int languageId) {
                m_english = languageId == 1;
                AppTranslator::setPreference(m_english ? "en" : "ru");
                refreshText();
            });
            content->addWidget(languages);
            m_stageElements[0].append(languages);
        } else if (step == 1) {
            auto* profile = new QWidget(page);
            auto* row = new QHBoxLayout(profile);
            row->setContentsMargins(0, 14, 0, 0);
            row->setSpacing(28);
            auto* avatarColumn = new QVBoxLayout;
            m_avatarButton = new QPushButton(profile);
            m_avatarButton->setObjectName("onboardingAvatar");
            m_avatarButton->setFixedSize(148, 148);
            m_avatarButton->setIconSize(QSize(144, 144));
            updateAvatar();
            connect(m_avatarButton, &QPushButton::clicked, this, &Onboarding::chooseAvatar);
            avatarColumn->addWidget(m_avatarButton, 0, Qt::AlignHCenter);
            auto* edit = new QPushButton(QIcon("assets/icons/gear.svg"), {}, profile);
            edit->setObjectName("onboardingAvatarEdit");
            edit->setFixedSize(36, 34);
            connect(edit, &QPushButton::clicked, this, &Onboarding::chooseAvatar);
            avatarColumn->addWidget(edit, 0, Qt::AlignHCenter);
            row->addLayout(avatarColumn);
            auto* field = new QVBoxLayout;
            field->setAlignment(Qt::AlignVCenter);
            field->setSpacing(8);
            m_nicknameLabel = new QLabel(profile);
            m_nickname = new QLineEdit(nickname, profile);
            m_nickname->setMinimumSize(280, 46);
            m_nickname->setMaxLength(60);
            m_nicknameLabel->setBuddy(m_nickname);
            field->addWidget(m_nicknameLabel);
            field->addWidget(m_nickname);
            row->addLayout(field, 1);
            connect(m_nickname, &QLineEdit::textChanged, this, [this] { refreshText(); });
            content->addWidget(profile, 0, Qt::AlignHCenter);
            m_stageElements[1].append(profile);
        } else {
            const QStringList names{"Spotify", "Яндекс Музыка", "Discord", "GitHub Cloud"};
            const QStringList marks{"S", "Я", "", "GH"};
            for (int service = 0; service < 4; ++service) {
                auto* card = new QWidget(page);
                card->setObjectName("onboardingService");
                card->setAttribute(Qt::WA_StyledBackground);
                card->setFixedHeight(72);
                auto* row = new QHBoxLayout(card);
                row->setContentsMargins(16, 8, 16, 8);
                row->setSpacing(14);
                auto* mark = new QLabel(marks.at(service), card);
                mark->setObjectName("onboardingServiceMark");
                mark->setAlignment(Qt::AlignCenter);
                mark->setFixedSize(40, 40);
                if (service == 2) mark->setPixmap(QIcon("assets/icons/discord.svg").pixmap(24, 24));
                row->addWidget(mark);
                auto* note = new QVBoxLayout;
                note->setAlignment(Qt::AlignVCenter);
                note->setSpacing(2);
                auto* name = new QLabel(names.at(service), card);
                name->setObjectName(service == 1 ? "onboardingYandex" : "trackRowTitle");
                note->addWidget(name);
                m_notes[service] = new QLabel(card);
                note->addWidget(m_notes[service]);
                row->addLayout(note, 1);
                m_states[service] = new QLabel(card);
                m_states[service]->setWordWrap(true);
                m_states[service]->setTextFormat(Qt::PlainText);
                m_states[service]->setFixedWidth(156);
                row->addWidget(m_states[service]);
                m_connect[service] = new QPushButton(card);
                m_connect[service]->setFixedSize(126, 36);
                connect(m_connect[service], &QPushButton::clicked, this, [this, service] { connectService(service); });
                row->addWidget(m_connect[service]);
                content->addWidget(card);
                m_stageElements[2].append(card);
            }
        }
        m_pages->addWidget(scroll);
    }

    auto* actions = new QHBoxLayout;
    m_back = new QPushButton(frame);
    m_back->setAccessibleName("onboardingBack");
    m_back->setMinimumSize(115, 42);
    m_next = new QPushButton(frame);
    m_next->setAccessibleName("onboardingNext");
    m_next->setObjectName("accentPrimaryBtn");
    m_next->setFixedSize(220, 42);
    auto* backArea = new QWidget(frame);
    backArea->setFixedWidth(220);
    auto* backRow = new QHBoxLayout(backArea);
    backRow->setContentsMargins(0, 0, 0, 0);
    backRow->addWidget(m_back, 0, Qt::AlignLeft);
    actions->addWidget(backArea);
    actions->addStretch();
    for (auto*& dot : m_progress) {
        dot = new QLabel(frame);
        dot->setObjectName("onboardingStep");
        dot->setFixedSize(10, 10);
        actions->addWidget(dot);
    }
    actions->addStretch();
    actions->addWidget(m_next);
    layout->addLayout(actions);
    connect(m_back, &QPushButton::clicked, this, [this] { setStage(m_pages->currentIndex() - 1); });
    connect(m_next, &QPushButton::clicked, this, [this] {
        const auto stage = m_pages->currentIndex();
        if (stage == 1) emit profileChanged(m_nickname->text().trimmed(), m_avatarPath);
        if (stage < 2) setStage(stage + 1);
        else if (m_spotify && m_yandex) {
            auto settings = preferences();
            settings.setValue("onboarding/complete", true);
            settings.remove("onboarding/stage");
            accept();
        }
    });
    setStage(qBound(0, preferences().value("onboarding/stage", 0).toInt(), 2));
}

void Onboarding::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (!m_firstShow) return;
    m_firstShow = false;
    animateStage(true);
}

void Onboarding::setStage(int stage) {
    const bool changed = stage != m_pages->currentIndex();
    m_pages->setCurrentIndex(stage);
    preferences().setValue("onboarding/stage", stage);
    refreshText();
    if (changed && isVisible()) animateStage(false);
}

void Onboarding::animateStage(bool initial) {
    if (m_stageAnimation) {
        m_stageAnimation->stop();
        m_stageAnimation->deleteLater();
    }
    for (const auto& step : m_stageElements) {
        for (auto* widget : step) widget->setGraphicsEffect(nullptr);
    }
    for (auto* dot : m_progress) dot->setGraphicsEffect(nullptr);
    if (preferences().value("interface/reduceMotion", false).toBool()) return;

    auto* transition = new QParallelAnimationGroup(this);
    m_stageAnimation = transition;
    const auto stage = m_pages->currentIndex();
    auto elements = m_stageElements[stage];
    elements.append(m_progress[stage]);
    for (int i = 0; i < elements.size(); ++i) {
        auto* opacity = new QGraphicsOpacityEffect(elements[i]);
        opacity->setOpacity(0.0);
        elements[i]->setGraphicsEffect(opacity);
        auto* sequence = new QSequentialAnimationGroup(transition);
        sequence->addPause(i * (initial ? 54 : 13));
        auto* fade = new QPropertyAnimation(opacity, "opacity");
        fade->setDuration(initial ? 290 : 185);
        fade->setStartValue(0.0);
        fade->setEndValue(1.0);
        fade->setEasingCurve(QEasingCurve::OutCubic);
        sequence->addAnimation(fade);
        transition->addAnimation(sequence);
    }
    connect(transition, &QAbstractAnimation::finished, this, [elements] {
        for (auto* widget : elements) widget->setGraphicsEffect(nullptr);
    });
    transition->start(QAbstractAnimation::DeleteWhenStopped);
}

void Onboarding::updateAvatar() {
    m_avatarButton->setIcon(SettingsDialog::createCircularAvatarPixmap(m_avatarPath, 144, QColor("#909090")));
}

void Onboarding::refreshText() {
    const auto l = [this](const char* ru, const char* en) { return QString::fromUtf8(m_english ? en : ru); };
    setWindowTitle(l("Первоначальная настройка Melodia", "Set up Melodia"));
    m_titles[0]->setText(l("Добро пожаловать в Melodia", "Welcome to Melodia"));
    m_captions[0]->setText(l("Вся ваша музыка в одном месте", "All your music in one place"));
    m_titles[1]->setText(l("Создайте свой профиль", "Create your profile"));
    m_captions[1]->setText(l("Сделайте Melodia своей", "Make Melodia yours"));
    m_titles[2]->setText(l("Подключите свои сервисы", "Connect your services"));
    m_captions[2]->setText(l("Настройте музыкальное пространство", "Set up your listening space"));
    m_restore->setText(l("Вход через GitHub Cloud", "Restore from GitHub Cloud"));
    m_restore->setVisible(m_pages->currentIndex() == 0);
    m_restore->setEnabled(!m_cloudBusy);
    m_nicknameLabel->setText(l("Никнейм", "Display name"));
    m_nickname->setPlaceholderText(l("Ваш никнейм", "Your display name"));
    const auto chooseImage = l("Выбрать изображение", "Choose image");
    m_avatarButton->setAccessibleName(chooseImage);
    m_avatarButton->setToolTip(chooseImage);
    if (auto* edit = findChild<QPushButton*>("onboardingAvatarEdit")) edit->setToolTip(chooseImage);
    m_minimize->setToolTip(l("Свернуть", "Minimize"));
    m_close->setToolTip(l("Закрыть", "Close"));
    m_language[m_english ? 1 : 0]->setChecked(true);
    m_back->setText(l("Назад", "Back"));
    const int stage = m_pages->currentIndex();
    m_back->setVisible(stage != 0);
    m_next->setText(stage == 2 ? l("Завершить настройку", "Finish setup") : l("Далее", "Next"));
    m_next->setEnabled(stage == 0 || (stage == 1 && !m_nickname->text().trimmed().isEmpty()) ||
                                     (stage == 2 && m_spotify && m_yandex));
    for (int i = 0; i < int(m_progress.size()); ++i) {
        auto* dot = m_progress[i];
        if (dot->property("active").isValid() && dot->property("active").toBool() == (i == stage)) continue;
        dot->setProperty("active", i == stage);
        dot->setAccessibleName(QString(l("Шаг %1 из 3", "Step %1 of 3")).arg(i + 1));
        dot->style()->unpolish(dot);
        dot->style()->polish(dot);
    }
    if (auto* name = findChild<QLabel*>("onboardingYandex")) name->setText(l("Яндекс Музыка", "Yandex Music"));
    m_notes[0]->setText(l("Музыка и медиатека · обязательно", "Playback and library · required"));
    m_notes[1]->setText(l("Музыка и Моя волна · обязательно", "Playback and My Wave · required"));
    m_notes[2]->setText(l("Отображение трека · необязательно", "Show your track · optional"));
    m_notes[3]->setText(l("Профиль и медиатека · необязательно", "Profile and library · optional"));
    for (auto* button : m_connect) button->setText(l("Подключить", "Connect"));
    m_connect[0]->setEnabled(!m_spotifyBusy);
    m_connect[1]->setEnabled(!m_yandexBusy);
    m_connect[3]->setEnabled(!m_cloudBusy);
    if (m_yandexAttempted && !m_yandexBusy && !m_yandex) m_connect[1]->setText(l("Повторить", "Retry"));
    if (!m_cloudMessage.isEmpty() && !m_cloudBusy && !m_cloud) m_connect[3]->setText(l("Повторить", "Retry"));
    const auto connected = l("Подключено", "Connected");
    const auto waiting = l("Ожидает подключения", "Waiting to connect");
    m_states[0]->setText(m_spotify ? connected : m_spotifyMessage.isEmpty() ? waiting : m_spotifyMessage);
    m_states[1]->setText(m_yandex ? connected : m_yandexBusy ? l("Подключаем…", "Connecting…")
                                        : m_yandexAttempted ? l("Ошибка подключения", "Connection failed") : waiting);
    m_states[2]->setText(m_discord ? l("Настроено", "Configured") : waiting);
    m_states[3]->setText(m_cloud ? l("Профиль восстановлен", "Profile restored") : m_cloudMessage.isEmpty() ? waiting : m_cloudMessage);
}

void Onboarding::connectService(int service) {
    if (service == 0) {
        const auto key = askSecret(this, "Spotify Soloist", m_english ? "Personal API key" : "Персональный API-ключ");
        if (!key.isEmpty()) emit spotifyConnect(key);
    } else if (service == 1) {
        const auto token = askSecret(this, m_english ? "Yandex Music" : "Яндекс Музыка",
                                     m_english ? "Personal access token" : "Персональный токен доступа");
        if (token.isEmpty()) return;
        m_yandexBusy = true;
        m_yandexAttempted = true;
        refreshText();
        emit yandexConnect(token);
    } else if (service == 2) {
        const auto id = ModalPanel::getText(this, "Discord", "Discord Application Client ID").trimmed();
        if (id.isEmpty()) return;
        m_discord = true;
        emit discordConfigure(id);
        refreshText();
    } else {
        restoreProfile();
    }
}

void Onboarding::restoreProfile() {
    const auto access = ModalPanel::credentials(
        this, "GitHub Cloud", m_english ? "GitHub access token" : "Токен доступа GitHub",
        m_english ? "Backup Gist ID" : "ID резервной копии Gist");
    if (!access) return;
    m_cloudBusy = true;
    m_cloudMessage = m_english ? "Restoring profile…" : "Восстанавливаем профиль…";
    refreshText();
    emit githubRestore(access->first, access->second);
}

void Onboarding::spotifyStatus(const QString& status, bool pending, bool authorized) {
    m_spotifyMessage = status;
    m_spotifyBusy = pending;
    m_spotify = authorized;
    refreshText();
}

void Onboarding::yandexStatus(bool authorized) {
    m_yandex = authorized;
    m_yandexBusy = false;
    refreshText();
}

void Onboarding::cloudStatus(bool restored, const QString& status) {
    m_cloudBusy = false;
    m_cloudMessage = status;
    m_cloud = restored;
    if (restored) setStage(2);
    else refreshText();
}

void Onboarding::chooseAvatar() {
    const auto path = QFileDialog::getOpenFileName(this, m_avatarButton->accessibleName(), {}, "Images (*.png *.jpg *.jpeg *.webp)");
    if (path.isEmpty()) return;
    const auto image = cropAvatar(this, path, m_english ? "Crop avatar" : "Кадрирование аватара",
                                  m_english ? "Use photo" : "Использовать фото");
    if (image.isNull()) return;
    QDir().mkpath("config");
    QSaveFile file("config/profile-avatar.png");
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit()) return;
    m_avatarPath = file.fileName();
    updateAvatar();
}
