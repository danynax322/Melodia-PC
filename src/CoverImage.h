#pragma once

#include <QBuffer>
#include <QFutureWatcher>
#include <QImageReader>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QtConcurrentRun>

#include <functional>
#include <utility>

namespace CoverImage {
inline constexpr qsizetype downloadLimit = 5 * 1024 * 1024;

inline QUrl remoteUrl(QString address) {
    address = address.trimmed();
    if (address.startsWith("//")) address.prepend("https:");
    static const QRegularExpression spotifyImage(R"(^spotify:image:([a-fA-F0-9]{40})$)");
    const auto spotify = spotifyImage.match(address);
    if (spotify.hasMatch()) address = "https://i.scdn.co/image/" + spotify.captured(1);
    const QUrl url(address);
    if (url.scheme() != "https" || url.host().isEmpty() || !url.userInfo().isEmpty()) return {};
    return url;
}

inline void limitDownload(QNetworkReply* reply) {
    reply->setReadBufferSize(downloadLimit + 1);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > downloadLimit) reply->abort();
    });
}

inline void decode(QByteArray bytes, QObject* receiver, std::function<void(const QImage&)> apply) {
    auto* watcher = new QFutureWatcher<QImage>(receiver);
    QObject::connect(watcher, &QFutureWatcher<QImage>::finished, receiver, [watcher, apply = std::move(apply)] {
        const auto image = watcher->result();
        watcher->deleteLater();
        apply(image);
    });
    watcher->setFuture(QtConcurrent::run([bytes = std::move(bytes)] {
        QBuffer buffer;
        buffer.setData(bytes);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        const auto size = reader.size();
        if (!size.isValid() || qint64(size.width()) * size.height() > 16'000'000) return QImage();
        if (qMax(size.width(), size.height()) > 192) {
            reader.setScaledSize(size.scaled(192, 192, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
        }
        return reader.read();
    }));
}
}
