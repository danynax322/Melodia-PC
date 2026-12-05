#pragma once

#include <QImage>

class QWidget;

QImage cropAvatar(QWidget* owner, const QString& file, const QString& title, const QString& acceptLabel);
