#pragma once

#include <QIcon>
#include <QPainter>
#include <QPixmapCache>

inline QIcon paletteIcon(const QString& path, const QColor& color) {
    const auto key = QStringLiteral("melodia/icon/") + color.name(QColor::HexArgb) + '/' + path;
    QPixmap cached;
    if (QPixmapCache::find(key, &cached)) return QIcon(cached);
    auto pixels = QIcon(path).pixmap(QSize(64, 64));
    if (pixels.isNull()) return {};
    QPainter painter(&pixels);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixels.rect(), color);
    painter.end();
    QPixmapCache::insert(key, pixels);
    return QIcon(pixels);
}
