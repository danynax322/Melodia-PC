#include "MelodiaComboBox.h"

#include <QAbstractItemView>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include "UiMotion.h"

MelodiaComboBox::MelodiaComboBox(QWidget* parent) : QComboBox(parent) {
    auto* list = view();
    auto* popup = list->window();
    popup->setObjectName("melodiaComboPopup");
    popup->setAttribute(Qt::WA_TranslucentBackground);
    popup->setAttribute(Qt::WA_NoSystemBackground);
    popup->setAutoFillBackground(false);
    if (auto* frame = qobject_cast<QFrame*>(popup)) frame->setFrameShape(QFrame::NoFrame);
    list->setFrameShape(QFrame::NoFrame);
    list->setAutoFillBackground(false);
    list->viewport()->setAutoFillBackground(false);
    list->setMouseTracking(true);
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
}

void MelodiaComboBox::showPopup() {
    auto* list = view();
    UiMotion::stop(list, "comboFade");
    const qreal start = m_closing && m_opacity ? m_opacity->opacity() : 0.08;
    m_closing = false;
    if (UiMotion::reduced()) {
        if (m_opacity) m_opacity->setEnabled(false);
        QComboBox::showPopup();
        return;
    }
    if (!m_opacity) {
        m_opacity = new QGraphicsOpacityEffect(list);
        list->setGraphicsEffect(m_opacity);
    }
    m_opacity->setOpacity(start);
    m_opacity->setEnabled(true);
    QComboBox::showPopup();
    if (!list->isVisible()) {
        m_opacity->setEnabled(false);
        return;
    }
    UiMotion::animate(list, "comboFade", start, 1.0, 145,
        [this](const QVariant& value) { m_opacity->setOpacity(value.toReal()); },
        [this] { m_opacity->setEnabled(false); });
}

void MelodiaComboBox::hidePopup() {
    auto* list = view();
    if (!list->isVisible() || UiMotion::reduced() || !m_opacity || m_closing) {
        UiMotion::stop(list, "comboFade");
        m_closing = false;
        if (m_opacity) m_opacity->setEnabled(false);
        QComboBox::hidePopup();
        return;
    }
    m_closing = true;
    const qreal start = m_opacity->isEnabled() ? m_opacity->opacity() : 1.0;
    m_opacity->setEnabled(true);
    UiMotion::animate(list, "comboFade", start, 0.0, 100,
        [this](const QVariant& value) { m_opacity->setOpacity(value.toReal()); },
        [this] {
            m_closing = false;
            QComboBox::hidePopup();
            m_opacity->setEnabled(false);
        }, QEasingCurve::InCubic);
}
