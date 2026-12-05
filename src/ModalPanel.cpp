#include "ModalPanel.h"
#include "UiMotion.h"

#include <QApplication>
#include "AppTranslator.h"
#include <QHideEvent>
#include <QLabel>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>

namespace {
QString label(const char* ru, const char* en) {
    const auto language = AppTranslator::preference();
    return QString::fromUtf8(language == "en" || (language == "system" && QLocale::system().language() != QLocale::Russian)
        ? en : ru);
}

void addPanelActions(ModalPanel& panel, QVBoxLayout& layout, const QString& submitText, bool cancel) {
    auto* row = new QHBoxLayout;
    row->addStretch();
    if (cancel) {
        auto* button = new QPushButton(label("Отмена", "Cancel"), &panel);
        QObject::connect(button, &QPushButton::clicked, &panel, &QDialog::reject);
        row->addWidget(button);
    }
    auto* submit = new QPushButton(submitText, &panel);
    submit->setObjectName("accentPrimaryBtn");
    submit->setAutoDefault(false);
    QObject::connect(submit, &QPushButton::clicked, &panel, &QDialog::accept);
    row->addWidget(submit);
    row->setSpacing(8);
    layout.addLayout(row);
}

QLabel* messageLabel(const QString& text, QWidget* parent) {
    auto* message = new QLabel(text, parent);
    message->setTextFormat(Qt::PlainText);
    message->setWordWrap(true);
    return message;
}
}

ModalPanel::ModalPanel(QWidget* owner) : QDialog(owner), m_host(owner->window()) {
    m_overlay = new QWidget(m_host);
    m_overlay->setObjectName("inlineModalOverlay");
    m_overlay->setAttribute(Qt::WA_StyledBackground);
    m_overlay->hide();
    auto* frame = new QWidget(m_overlay);
    frame->setObjectName("inlineModalFrame");
    frame->setAttribute(Qt::WA_StyledBackground);
    frame->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    auto* outer = new QVBoxLayout(m_overlay);
    outer->setContentsMargins(30, 22, 30, 22);
    outer->addWidget(frame, 0, Qt::AlignCenter);
    auto* body = new QVBoxLayout(frame);
    body->setContentsMargins(18, 14, 18, 14);
    m_title = new QLabel(frame);
    m_title->setObjectName("mainSectionTitle");
    m_title->setTextFormat(Qt::PlainText);
    m_title->setWordWrap(true);
    body->addWidget(m_title);
    connect(this, &QWidget::windowTitleChanged, m_title, &QLabel::setText);

    setParent(frame, Qt::Widget);
    setObjectName("inlineModalBody");
    body->addWidget(this);
    m_overlay->setFocusPolicy(Qt::StrongFocus);
}

ModalPanel::~ModalPanel() {
    qApp->removeEventFilter(this);
    if (m_overlay) {
        m_overlay->hide();
        m_overlay->deleteLater();
    }
}

void ModalPanel::setVisible(bool visible) {
    if (visible && m_host && m_overlay) {
        m_previousFocus = QApplication::focusWidget();
        m_overlay->setGeometry(m_host->rect());
        parentWidget()->setMaximumWidth(qMax(260, qMin(820, m_host->width() - 60)));
        m_overlay->show();
        m_overlay->raise();
    }
    QDialog::setVisible(visible);
    if (!visible && m_overlay) m_overlay->hide();
}

void ModalPanel::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    setFocus(Qt::OtherFocusReason);
    focusNextChild();
    qApp->installEventFilter(this);

    UiMotion::fadeIn(m_overlay, 165, 0.12);
}

void ModalPanel::hideEvent(QHideEvent* event) {
    qApp->removeEventFilter(this);
    if (m_overlay) {
        UiMotion::stop(m_overlay, "motionOpacity");
        m_overlay->setGraphicsEffect(nullptr);
        m_overlay->hide();
    }
    if (m_previousFocus && !isAncestorOf(m_previousFocus)) m_previousFocus->setFocus();
    QDialog::hideEvent(event);
}

bool ModalPanel::focusNextPrevChild(bool next) {
    auto* current = QApplication::focusWidget();
    if (!current || !isAncestorOf(current)) current = this;
    auto* target = current;
    do {
        target = next ? target->nextInFocusChain() : target->previousInFocusChain();
        if (isAncestorOf(target) && target->isVisible() && target->isEnabled() &&
            (target->focusPolicy() & Qt::TabFocus)) {
            target->setFocus(next ? Qt::TabFocusReason : Qt::BacktabFocusReason);
            return true;
        }
    } while (target != current);
    return false;
}

bool ModalPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_host) {
        if (event->type() == QEvent::Resize && m_overlay) m_overlay->setGeometry(m_host->rect());
        if (event->type() == QEvent::Close) reject();
    }
    auto* widget = qobject_cast<QWidget*>(watched);
    if (!widget || widget->window() != m_host || widget == this || isAncestorOf(widget))
        return QDialog::eventFilter(watched, event);

    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
    case QEvent::Shortcut:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::Wheel:
        return true;
    default:
        return QDialog::eventFilter(watched, event);
    }
}

QString ModalPanel::getText(QWidget* owner, const QString& title, const QString& prompt, QLineEdit::EchoMode mode,
                            const QString& value, bool* accepted) {
    ModalPanel panel(owner);
    panel.setWindowTitle(title);
    panel.setMinimumWidth(360);
    auto* layout = new QVBoxLayout(&panel);
    auto* message = messageLabel(prompt, &panel);
    auto* edit = new QLineEdit(value, &panel);
    edit->setEchoMode(mode);
    if (mode == QLineEdit::Password)
        edit->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
    message->setBuddy(edit);
    layout->addWidget(message);
    layout->addWidget(edit);
    addPanelActions(panel, *layout, label("Продолжить", "Continue"), true);
    connect(edit, &QLineEdit::returnPressed, &panel, &QDialog::accept);
    edit->selectAll();
    const bool ok = panel.exec() == QDialog::Accepted;
    if (accepted) *accepted = ok;
    return ok ? edit->text() : QString();
}

std::optional<QPair<QString, QString>> ModalPanel::credentials(
    QWidget* owner, const QString& title, const QString& tokenPrompt, const QString& idPrompt,
    const QString& token, const QString& id, bool requireId) {
    ModalPanel panel(owner);
    panel.setWindowTitle(title);
    panel.setMinimumWidth(380);
    auto* layout = new QVBoxLayout(&panel);
    auto* tokenEdit = new QLineEdit(token, &panel);
    tokenEdit->setEchoMode(QLineEdit::Password);
    tokenEdit->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
    auto* tokenLabel = messageLabel(tokenPrompt, &panel);
    tokenLabel->setBuddy(tokenEdit);
    layout->addWidget(tokenLabel);
    layout->addWidget(tokenEdit);
    auto* idEdit = new QLineEdit(id, &panel);
    if (!idPrompt.isEmpty()) {
        auto* idLabel = messageLabel(idPrompt, &panel);
        idLabel->setBuddy(idEdit);
        layout->addWidget(idLabel);
        layout->addWidget(idEdit);
    } else {
        idEdit->hide();
    }
    addPanelActions(panel, *layout, label("Продолжить", "Continue"), true);
    auto* submit = panel.findChild<QPushButton*>("accentPrimaryBtn");
    const auto validate = [=] {
        submit->setEnabled(!tokenEdit->text().trimmed().isEmpty() && (!requireId || !idEdit->text().trimmed().isEmpty()));
    };
    connect(tokenEdit, &QLineEdit::textChanged, &panel, validate);
    connect(idEdit, &QLineEdit::textChanged, &panel, validate);
    connect(idEdit, &QLineEdit::returnPressed, submit, &QPushButton::click);
    validate();
    tokenEdit->selectAll();
    if (panel.exec() != QDialog::Accepted) return std::nullopt;
    return qMakePair(tokenEdit->text().trimmed(), idEdit->text().trimmed());
}

bool ModalPanel::confirm(QWidget* owner, const QString& title, const QString& message) {
    ModalPanel panel(owner);
    panel.setWindowTitle(title);
    panel.setMinimumWidth(360);
    auto* layout = new QVBoxLayout(&panel);
    layout->addWidget(messageLabel(message, &panel));
    addPanelActions(panel, *layout, label("Подтвердить", "Confirm"), true);
    return panel.exec() == QDialog::Accepted;
}

void ModalPanel::notify(QWidget* owner, const QString& title, const QString& message) {
    ModalPanel panel(owner);
    panel.setWindowTitle(title);
    panel.setMinimumWidth(360);
    auto* layout = new QVBoxLayout(&panel);
    layout->addWidget(messageLabel(message, &panel));
    addPanelActions(panel, *layout, label("Закрыть", "Close"), false);
    panel.exec();
}
