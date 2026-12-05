#pragma once

#include <QColor>
#include <QEasingCurve>
#include <QIcon>
#include <QVariant>
#include <QWidget>
#include <functional>

class QAbstractButton;

namespace UiMotion {
bool reduced();
void setReduced(bool reduced);

void animate(QWidget* owner, const QString& channel, const QVariant& from, const QVariant& to,
             int milliseconds, std::function<void(const QVariant&)> update,
             std::function<void()> finish = {}, QEasingCurve easing = QEasingCurve::OutCubic);
void stop(QWidget* owner, const QString& channel);
void fadeIn(QWidget* widget, int milliseconds = 145, qreal initialOpacity = 0.45);
void setFadedVisible(QWidget* widget, bool visible);
void setExpanded(QWidget* widget, bool expanded);
QIcon blendIcon(const QPixmap& previous, const QPixmap& next, qreal progress);
void feedback(QAbstractButton* button, const QColor& color, int radius, bool activated = false);
}
