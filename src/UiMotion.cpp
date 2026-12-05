#include "UiMotion.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QGraphicsOpacityEffect>
#include <QLayout>
#include <QPainter>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QStyleOptionButton>
#include <QVariantAnimation>

namespace {
QSet<QVariantAnimation*> activeAnimations;
constexpr auto reduceMotionProperty = "melodiaReduceMotion";
constexpr auto opacityChannel = "motionOpacity";

class FeedbackLayer final : public QWidget {
public:
    explicit FeedbackLayer(QAbstractButton* parent) : QWidget(parent) {
        setObjectName("motionButtonFeedback");
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    QColor color;
    qreal intensity = 0;
    int radius = 0;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        auto fill = color;
        fill.setAlphaF(intensity);
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), radius, radius);
    }
};

QGraphicsOpacityEffect* motionEffect(QWidget* widget) {
    auto* effect = widget->graphicsEffect();
    if (effect && effect->objectName() != opacityChannel) return nullptr;
    if (effect) return static_cast<QGraphicsOpacityEffect*>(effect);
    auto* opacity = new QGraphicsOpacityEffect(widget);
    opacity->setObjectName(opacityChannel);
    opacity->setOpacity(1);
    widget->setGraphicsEffect(opacity);
    return opacity;
}
}

bool UiMotion::reduced() {
    const auto value = qApp->property(reduceMotionProperty);
    return value.isValid() ? value.toBool()
        : QSettings("Melodia", "Melodia").value("interface/reduceMotion", false).toBool();
}

void UiMotion::setReduced(bool reduce) {
    qApp->setProperty(reduceMotionProperty, reduce);
    if (!reduce) return;
    const auto animations = activeAnimations;
    for (auto* animation : animations) {
        if (activeAnimations.contains(animation)) animation->setCurrentTime(animation->duration());
    }
}

void UiMotion::stop(QWidget* owner, const QString& channel) {
    if (auto* running = owner->findChild<QVariantAnimation*>(channel, Qt::FindDirectChildrenOnly)) {
        running->stop();
        activeAnimations.remove(running);
        running->setObjectName({});
        running->deleteLater();
    }
}

void UiMotion::animate(QWidget* owner, const QString& channel, const QVariant& from, const QVariant& to,
                       int milliseconds, std::function<void(const QVariant&)> update,
                       std::function<void()> finish, QEasingCurve easing) {
    stop(owner, channel);
    if (reduced() || from == to) {
        update(to);
        if (finish) finish();
        return;
    }
    auto* animation = new QVariantAnimation(owner);
    animation->setObjectName(channel);
    animation->setStartValue(from);
    animation->setEndValue(to);
    animation->setDuration(milliseconds);
    animation->setEasingCurve(easing);
    update(from);
    QObject::connect(animation, &QVariantAnimation::valueChanged, owner, std::move(update));
    QObject::connect(animation, &QVariantAnimation::finished, owner, [animation, finish = std::move(finish)] {
        activeAnimations.remove(animation);
        animation->setObjectName({});
        animation->deleteLater();
        if (finish) finish();
    });
    QObject::connect(animation, &QObject::destroyed, [animation] { activeAnimations.remove(animation); });
    activeAnimations.insert(animation);
    animation->start();
}

void UiMotion::fadeIn(QWidget* widget, int milliseconds, qreal initialOpacity) {
    if (!widget || !widget->isVisible() || reduced()) return;
    auto* effect = motionEffect(widget);
    if (!effect) return;
    const qreal start = effect->isEnabled() && effect->opacity() < 1
        ? effect->opacity() : initialOpacity;
    effect->setEnabled(true);
    animate(widget, opacityChannel, start, 1.0, milliseconds,
            [effect](const QVariant& value) { effect->setOpacity(value.toReal()); },
            [widget] { widget->setGraphicsEffect(nullptr); });
}

void UiMotion::setFadedVisible(QWidget* widget, bool visible) {
    if (reduced()) {
        widget->setVisible(visible);
        return;
    }
    auto* effect = motionEffect(widget);
    if (!effect) {
        widget->setVisible(visible);
        return;
    }
    const qreal start = widget->isHidden() ? 0.0 : effect->opacity();
    if (visible) widget->show();
    effect->setEnabled(true);
    animate(widget, opacityChannel, start, visible ? 1.0 : 0.0, visible ? 160 : 120,
            [effect](const QVariant& value) { effect->setOpacity(value.toReal()); },
            [widget, visible] {
                if (!visible) widget->hide();
                widget->setGraphicsEffect(nullptr);
            });
}

void UiMotion::setExpanded(QWidget* widget, bool expanded) {
    if (reduced()) {
        widget->setMaximumHeight(QWIDGETSIZE_MAX);
        widget->setVisible(expanded);
        return;
    }
    const int from = widget->isHidden() ? 0 : widget->height();
    if (expanded) {
        if (widget->layout()) widget->layout()->activate();
        widget->setMaximumHeight(from);
        widget->show();
    }
    const int to = expanded ? widget->sizeHint().height() : 0;
    animate(widget, "motionExpansion", from, to, expanded ? 200 : 165,
            [widget](const QVariant& value) { widget->setMaximumHeight(value.toInt()); },
            [widget, expanded] {
                if (!expanded) widget->hide();
                widget->setMaximumHeight(QWIDGETSIZE_MAX);
            });
}

QIcon UiMotion::blendIcon(const QPixmap& previous, const QPixmap& next, qreal progress) {
    auto frame = next;
    frame.fill(Qt::transparent);
    QPainter painter(&frame);
    painter.setOpacity(1 - progress);
    painter.drawPixmap(0, 0, previous);
    painter.setCompositionMode(QPainter::CompositionMode_Plus);
    painter.setOpacity(progress);
    painter.drawPixmap(0, 0, next);
    painter.end();
    return QIcon(frame);
}

void UiMotion::feedback(QAbstractButton* button, const QColor& color, int radius, bool activated) {
    if (!button->isEnabled() || !button->isVisible() || reduced()) return;
    auto* layer = static_cast<FeedbackLayer*>(
        button->findChild<QWidget*>("motionButtonFeedback", Qt::FindDirectChildrenOnly));
    const qreal target = button->isDown() ? 0.17 : (button->underMouse() ? 0.075 : 0.0);
    if (!layer && target == 0 && !activated) return;
    if (!layer) layer = new FeedbackLayer(button);
    QRect bounds = button->rect();
    if (qobject_cast<QCheckBox*>(button)) {
        QStyleOptionButton option;
        option.initFrom(button);
        bounds = button->style()->subElementRect(QStyle::SE_CheckBoxIndicator, &option, button);
        radius = 4;
    }
    layer->setGeometry(bounds);
    layer->color = color;
    layer->radius = radius;
    layer->show();
    layer->raise();
    const qreal from = activated ? qMax(layer->intensity, 0.18) : layer->intensity;
    animate(layer, "motionFeedback", from, target, button->isDown() ? 85 : 130,
            [layer](const QVariant& value) { layer->intensity = value.toReal(); layer->update(); },
            [layer] { if (layer->intensity == 0 || reduced()) layer->hide(); });
}
