#pragma once

#include <QComboBox>
#include <QPointer>

class QGraphicsOpacityEffect;

class MelodiaComboBox final : public QComboBox {
public:
    explicit MelodiaComboBox(QWidget* parent = nullptr);
    void showPopup() override;
    void hidePopup() override;

private:
    QPointer<QGraphicsOpacityEffect> m_opacity;
    bool m_closing = false;
};
