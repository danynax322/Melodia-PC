#include "AvatarCrop.h"
#include "ModalPanel.h"

#include <QImageReader>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

QImage cropAvatar(QWidget* owner, const QString& file, const QString& title, const QString& acceptLabel) {
    QImageReader reader(file);
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (size.isValid() && qMax(size.width(), size.height()) > 1200)
        reader.setScaledSize(size.scaled(1200, 1200, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    const auto image = reader.read();
    if (image.isNull()) return {};

    ModalPanel panel(owner);
    panel.setWindowTitle(title);
    panel.setMinimumWidth(300);
    auto* layout = new QVBoxLayout(&panel);
    auto* preview = new QLabel(&panel);
    preview->setAlignment(Qt::AlignCenter);
    auto* slider = new QSlider(Qt::Horizontal, &panel);
    slider->setRange(0, 100);
    slider->setValue(50);
    const int side = qMin(image.width(), image.height());
    slider->setEnabled(image.width() != image.height());
    const auto crop = [&] {
        return image.copy((image.width() - side) * slider->value() / 100,
                          (image.height() - side) * slider->value() / 100, side, side);
    };
    const auto update = [&] {
        preview->setPixmap(QPixmap::fromImage(crop().scaled(160, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    };
    update();
    QObject::connect(slider, &QSlider::valueChanged, &panel, update);
    auto* save = new QPushButton(acceptLabel, &panel);
    save->setObjectName("accentPrimaryBtn");
    QObject::connect(save, &QPushButton::clicked, &panel, &QDialog::accept);
    layout->addWidget(preview);
    layout->addWidget(slider);
    layout->addWidget(save, 0, Qt::AlignRight);
    if (panel.exec() != QDialog::Accepted) return {};
    return crop().scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}
