#include "HomePage.h"
#include "ModalPanel.h"
#include "CoverImage.h"
#include "UiMotion.h"
#include "PaletteIcon.h"

#include <QColor>
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPixmapCache>
#include <QPointer>
#include <QPushButton>
#include <QShowEvent>
#include <QSet>
#include <QToolButton>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QResizeEvent>
#include <QSaveFile>
#include <QSettings>
#include <QSlider>
#include <QTime>
#include <QTimer>
#include <QUrl>

namespace {
constexpr int historyLimit = 64;
constexpr auto historyFile = "config/recent-listening.json";

QString publicCover(const QString& value) {
    QUrl url(value);
    if (url.scheme() != "https" || url.host().isEmpty() || !url.userInfo().isEmpty()) return {};
    url.setQuery(QString{});
    url.setFragment(QString{});
    return url.toString();
}

void clearWidgets(QLayout* layout) {
    while (auto* item = layout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

class ServiceTile final : public QPushButton {
public:
    ServiceTile(const QString& title, const QString& source, QWidget* parent)
        : QPushButton(title, parent), m_source(source),
          m_path("config/home/" + source.toLower() + ".png"), m_image(m_path) {
        setMinimumHeight(112);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
        QSettings settings("Melodia", "Melodia");
        m_x = qBound(0, settings.value(m_source + "/tileCropX", 50).toInt(), 100);
        m_y = qBound(0, settings.value(m_source + "/tileCropY", 50).toInt(), 100);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto bounds = QRectF(rect()).adjusted(1, 1, -1, -1);
        QPainterPath clip;
        clip.addRoundedRect(bounds, 14, 14);
        painter.setClipPath(clip);
        const bool hasImage = !m_image.isNull();
        const QColor foreground = hasImage ? QColor(Qt::white) : palette().color(QPalette::WindowText);
        if (!hasImage) {
            painter.fillRect(bounds, palette().color(QPalette::Window));
            QLinearGradient fallback(bounds.topLeft(), bounds.bottomRight());
            QColor shade = foreground;
            shade.setAlpha(32);
            fallback.setColorAt(0, shade);
            shade.setAlpha(9);
            fallback.setColorAt(1, shade);
            painter.fillRect(bounds, fallback);
        }
        if (hasImage) {
            const qreal scale = qMax(bounds.width() / m_image.width(), bounds.height() / m_image.height());
            const QSizeF size(bounds.width() / scale, bounds.height() / scale);
            const QRectF crop((m_image.width() - size.width()) * m_x / 100.0,
                              (m_image.height() - size.height()) * m_y / 100.0, size.width(), size.height());
            painter.drawImage(bounds, m_image, crop);
            QLinearGradient shadow(bounds.topLeft(), bounds.topRight());
            shadow.setColorAt(0, QColor(0, 0, 0, 225));
            shadow.setColorAt(0.78, QColor(0, 0, 0, 164));
            shadow.setColorAt(1, QColor(0, 0, 0, 75));
            painter.fillRect(bounds, shadow);
        }
        if (underMouse() || isDown()) painter.fillRect(bounds, isDown() ? QColor(0, 0, 0, 38)
                                                                        : QColor(255, 255, 255, 20));
        auto titleFont = font();
        titleFont.setPointSizeF(qMax(13.0, titleFont.pointSizeF() * 1.18));
        titleFont.setBold(true);
        painter.setFont(titleFont);
        painter.setPen(foreground);
        painter.drawText(bounds.adjusted(18, 0, -40, -14), Qt::AlignBottom | Qt::AlignLeft, text());
        const QPointF arrow(bounds.right() - 22, bounds.bottom() - 27);
        painter.setPen(QPen(foreground, 1.6, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(arrow + QPointF(-6, 0), arrow + QPointF(4, 0));
        painter.drawLine(arrow + QPointF(0, -4), arrow + QPointF(4, 0));
        painter.drawLine(arrow + QPointF(4, 0), arrow + QPointF(0, 4));
        if (hasFocus()) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(foreground, 2));
            painter.drawPath(clip);
        }
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        QMenu menu(this);
        menu.addAction(tr("Изменить изображение"), this, &ServiceTile::selectImage);
        menu.addAction(tr("Настроить кадрирование"), this, &ServiceTile::adjustCrop)->setEnabled(!m_image.isNull());
        menu.addAction(tr("Восстановить стандартное изображение"), this, [this] {
            if (!QFile::remove(m_path)) return;
            m_image = {};
            setCrop(50, 50);
        })->setEnabled(!m_image.isNull());
        menu.exec(event->globalPos());
    }

private:
    void selectImage() {
        const auto file = QFileDialog::getOpenFileName(this, tr("Изменить изображение"), {},
                                                       tr("Изображения (*.png *.jpg *.jpeg *.webp)"));
        if (file.isEmpty()) return;
        QImageReader reader(file);
        reader.setAutoTransform(true);
        const auto size = reader.size();
        if (size.isValid() && qMax(size.width(), size.height()) > 1600)
            reader.setScaledSize(size.scaled(1600, 1600, Qt::KeepAspectRatio));
        const auto image = reader.read();
        QDir().mkpath("config/home");
        QSaveFile output(m_path);
        if (image.isNull() || !output.open(QIODevice::WriteOnly) || !image.save(&output, "PNG") || !output.commit()) {
            ModalPanel::notify(this, text(), tr("Не удалось сохранить изображение"));
            return;
        }
        m_image = image;
        setCrop(50, 50);
        adjustCrop();
    }

    void adjustCrop() {
        const int oldX = m_x;
        const int oldY = m_y;
        ModalPanel dialog(this);
        dialog.setWindowTitle(tr("Настроить кадрирование"));
        auto* layout = new QVBoxLayout(&dialog);
        auto* preview = new ServiceTile(text(), m_source, &dialog);
        preview->setEnabled(false);
        preview->setMinimumWidth(280);
        layout->addWidget(preview);
        auto* horizontal = new QSlider(Qt::Horizontal, &dialog);
        auto* vertical = new QSlider(Qt::Horizontal, &dialog);
        horizontal->setRange(0, 100);
        vertical->setRange(0, 100);
        horizontal->setValue(oldX);
        vertical->setValue(oldY);
        layout->addWidget(new QLabel(tr("По горизонтали"), &dialog));
        layout->addWidget(horizontal);
        layout->addWidget(new QLabel(tr("По вертикали"), &dialog));
        layout->addWidget(vertical);
        connect(horizontal, &QSlider::valueChanged, preview, [preview](int value) {
            preview->m_x = value;
            preview->update();
        });
        connect(vertical, &QSlider::valueChanged, preview, [preview](int value) {
            preview->m_y = value;
            preview->update();
        });
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
        layout->addWidget(buttons);
        buttons->button(QDialogButtonBox::Save)->setText(tr("Сохранить"));
        buttons->button(QDialogButtonBox::Cancel)->setText(tr("Отмена"));
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted) setCrop(horizontal->value(), vertical->value());
    }

    void setCrop(int x, int y) {
        m_x = x;
        m_y = y;
        QSettings settings("Melodia", "Melodia");
        settings.setValue(m_source + "/tileCropX", x);
        settings.setValue(m_source + "/tileCropY", y);
        update();
    }

    QString m_source;
    QString m_path;
    QImage m_image;
    int m_x = 50;
    int m_y = 50;
};
}

HomePage::HomePage(QWidget* parent) : QScrollArea(parent) {
    m_images = new QNetworkAccessManager(this);
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setObjectName("homePage");
    viewport()->setObjectName("homeViewport");
    auto* body = new QWidget;
    body->setObjectName("homeBody");
    auto* outer = new QVBoxLayout(body);
    outer->setContentsMargins(20, 15, 20, 22);
    m_content = new QWidget(body);
    m_content->setMaximumWidth(1440);
    outer->addWidget(m_content, 0, Qt::AlignHCenter);
    outer->addStretch();
    auto* layout = new QVBoxLayout(m_content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);
    m_greeting = new QLabel(body);
    m_greeting->setObjectName("homeGreeting");
    m_greeting->setTextFormat(Qt::PlainText);
    m_greeting->setWordWrap(true);
    layout->addWidget(m_greeting);
    auto* services = new QHBoxLayout;
    services->setSpacing(12);
    auto* spotify = new ServiceTile("Spotify", "Spotify", body);
    auto* yandex = new ServiceTile(tr("Яндекс Музыка"), "Yandex", body);
    spotify->setObjectName("homeSpotify");
    yandex->setObjectName("homeYandex");
    services->addWidget(spotify, 1);
    services->addWidget(yandex, 1);
    connect(spotify, &QPushButton::clicked, this, [this] { emit openService("Spotify"); });
    connect(yandex, &QPushButton::clicked, this, [this] { emit openService("Yandex"); });
    layout->addLayout(services);
    layout->addSpacing(6);

    auto* albumsHeading = new QLabel(tr("Недавние альбомы"), body);
    albumsHeading->setObjectName("homeHeading");
    layout->addWidget(albumsHeading);
    m_albums = new QGridLayout;
    m_albums->setSpacing(8);
    layout->addLayout(m_albums);
    layout->addSpacing(6);
    auto* tracksHeading = new QLabel(tr("Недавние треки"), body);
    tracksHeading->setObjectName("homeHeading");
    layout->addWidget(tracksHeading);
    m_recent = new QGridLayout;
    m_recent->setSpacing(8);
    layout->addLayout(m_recent);

    layout->addStretch();
    setWidget(body);
    body->setAutoFillBackground(false);
    viewport()->setAutoFillBackground(false);

    QFile file(historyFile);
    if (file.open(QIODevice::ReadOnly) && file.size() <= 512 * 1024) {
        const auto entries = QJsonDocument::fromJson(file.readAll()).array();
        for (const auto& entry : entries) {
            const auto o = entry.toObject();
            TrackItemData track;
            track.trackId = o.value("id").toString();
            track.service = o.value("source").toString();
            track.title = o.value("title").toString();
            track.artist = o.value("artist").toString();
            track.albumId = o.value("albumId").toString();
            track.albumName = o.value("album").toString();
            track.coverUrl = publicCover(o.value("cover").toString());
            track.url = o.value("uri").toString();
            if (track.service == "Spotify") track.spotifyUri = track.url;
            const bool playable = (track.service == "Spotify" && track.url.startsWith("spotify:track:"))
                || (track.service == "Yandex" && track.url.startsWith("ym_track://"))
                || (track.service == "Local" && QFileInfo(track.url).isAbsolute());
            if (playable && !track.trackId.isEmpty() && !track.title.isEmpty()) m_history.append(track);
            if (m_history.size() >= historyLimit) break;
        }
    }

    auto* clock = new QTimer(this);
    connect(clock, &QTimer::timeout, this, &HomePage::updateGreeting);
    clock->start(30000);
    updateGreeting();
}

void HomePage::setIconColor(const QColor& color) {
    m_iconColor = color;
    for (auto* button : findChildren<QToolButton*>()) {
        const auto path = button->property("fallbackIcon").toString();
        if (!path.isEmpty()) button->setIcon(paletteIcon(path, m_iconColor));
    }
}

void HomePage::setNickname(const QString& nickname) {
    m_nickname = nickname.trimmed();
    updateGreeting();
}

void HomePage::updateGreeting() {
    const auto hour = QTime::currentTime().hour();
    const auto greeting = hour < 5 ? tr("Доброй ночи") : hour < 12 ? tr("Доброе утро")
        : hour < 18 ? tr("Добрый день") : hour < 23 ? tr("Добрый вечер") : tr("Доброй ночи");
    m_greeting->setText(m_nickname.isEmpty() ? greeting : tr("%1, %2").arg(greeting, m_nickname));
}

void HomePage::recordPlayback(const TrackItemData& track) {
    if (track.trackId.isEmpty() || track.title.isEmpty()) return;

    TrackItemData recent;
    recent.trackId = track.trackId;
    recent.service = track.service;
    recent.title = track.title;
    recent.artist = track.artist;
    recent.albumId = track.albumId;
    recent.albumName = track.albumName;
    recent.coverUrl = publicCover(track.coverUrl);
    if (recent.service == "Spotify" && track.spotifyUri.startsWith("spotify:track:")) {
        recent.url = recent.spotifyUri = track.spotifyUri;
    } else if (recent.service == "Yandex" && track.trackId.startsWith("ym_")) {
        recent.url = "ym_track://" + track.trackId.mid(3);
    } else if (recent.service == "Local" && QFileInfo(track.url).isAbsolute()) {
        recent.url = track.url;
    } else {
        return;
    }
    m_history.removeIf([&recent](const TrackItemData& previous) { return recent.matches(previous); });
    m_history.prepend(recent);
    if (m_history.size() > historyLimit) m_history.removeLast();
    QJsonArray history;
    for (const auto& item : m_history) {
        history.append(QJsonObject{{"id", item.trackId}, {"source", item.service}, {"title", item.title},
                                   {"artist", item.artist}, {"albumId", item.albumId}, {"album", item.albumName},
                                   {"cover", item.coverUrl}, {"uri", item.url}});
    }
    QDir().mkpath("config");
    QSaveFile output(historyFile);
    if (output.open(QIODevice::WriteOnly)) {
        output.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        const auto data = QJsonDocument(history).toJson(QJsonDocument::Compact);
        if (output.write(data) == data.size()) output.commit();
    }
    m_historyDirty = true;
    if (isVisible()) showHistory();
}

void HomePage::showEvent(QShowEvent* event) {
    QScrollArea::showEvent(event);
    updateGreeting();
    if (m_historyDirty) showHistory();
}

void HomePage::resizeEvent(QResizeEvent* event) {
    QScrollArea::resizeEvent(event);
    if (!m_content) return;
    const int available = qBound(1, viewport()->width() - 40, 1440);
    if (m_content->width() == available) return;
    m_content->setFixedWidth(available);
    const int albumColumns = qBound(2, (available + 8) / 154, 7);
    const int trackColumns = available >= 1000 ? 3 : (available >= 540 ? 2 : 1);
    m_albumColumns = albumColumns;
    m_columns = trackColumns;
    arrangeHistory();
}

void HomePage::showHistory() {
    m_historyDirty = false;
    clearWidgets(m_albums);
    clearWidgets(m_recent);
    m_albumCards.clear();
    m_trackCards.clear();
    QSet<QString> albums;
    const auto visible = m_history.mid(0, 8);
    for (const auto& track : m_history) {
        const auto key = track.service + ':' + track.albumId;
        if (track.albumId.isEmpty() || track.albumName.isEmpty() || albums.contains(key)) continue;
        albums.insert(key);
        auto* button = new QToolButton(m_content);
        button->setObjectName("homeHistoryCard");
        button->setCursor(Qt::PointingHandCursor);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setProperty("fallbackIcon", "assets/icons/playlists.svg");
        button->setIcon(paletteIcon("assets/icons/playlists.svg", m_iconColor));
        button->setIconSize(QSize(118, 118));
        button->setMinimumSize(118, 150);
        button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        const auto name = QFontMetrics(button->font()).elidedText(track.albumName, Qt::ElideRight, 108);
        button->setText(name);
        button->setToolTip(track.albumName + " · " + track.artist);
        const QVariantMap album{{"id", track.albumId}, {"source", track.service}, {"kind", "album"},
                                {"title", track.albumName}, {"cover_url", track.coverUrl}};
        connect(button, &QToolButton::clicked, this, [this, album] { emit openAlbum(album); });
        m_albumCards.append(button);
        loadCover(button, track.coverUrl);
        if (albums.size() >= 10) break;
    }
    if (albums.isEmpty()) {
        auto* empty = new QLabel(tr("Здесь появятся альбомы из вашей истории"), m_content);
        empty->setObjectName("modalHintLabel");
        m_albums->addWidget(empty, 0, 0);
    }

    if (visible.isEmpty()) {
        auto* empty = new QLabel(tr("Здесь появятся прослушанные треки"), m_content);
        empty->setObjectName("modalHintLabel");
        m_recent->addWidget(empty, 0, 0);
    }
    for (int i = 0; i < visible.size(); ++i) {
        const auto& track = visible[i];
        auto* button = new QToolButton(m_content);
        button->setObjectName("homeHistoryTrack");
        button->setCursor(Qt::PointingHandCursor);
        button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setProperty("fallbackIcon", "assets/icons/play.svg");
        button->setIcon(paletteIcon("assets/icons/play.svg", m_iconColor));
        button->setIconSize(QSize(38, 38));
        button->setMinimumHeight(54);
        button->setToolTip(track.title + " · " + track.artist);
        connect(button, &QToolButton::clicked, this, [this, visible, i] { emit playRecent(visible, i); });
        m_trackCards.append(button);
        loadCover(button, track.coverUrl);
    }
    arrangeHistory();
}

void HomePage::arrangeHistory() {
    if (!m_albums || !m_recent) return;
    for (int i = 0; i < 7; ++i) m_albums->setColumnStretch(i, i < m_albumColumns ? 1 : 0);
    for (int i = 0; i < 3; ++i) m_recent->setColumnStretch(i, i < m_columns ? 1 : 0);
    for (int i = 0; i < m_albumCards.size(); ++i) {
        m_albums->addWidget(m_albumCards[i], i / m_albumColumns, i % m_albumColumns);
    }
    for (int i = 0; i < m_trackCards.size(); ++i) {
        auto* button = m_trackCards[i];
        const auto& track = m_history[i];
        const auto font = QFontMetrics(button->font());
        const int captionWidth = qMax(90, m_content->width() / m_columns - 72);
        button->setText(font.elidedText(track.title, Qt::ElideRight, captionWidth) + "\n" +
                        font.elidedText(track.artist, Qt::ElideRight, captionWidth));
        m_recent->addWidget(button, i / m_columns, i % m_columns);
    }
}

void HomePage::loadCover(QToolButton* button, const QString& url) {
    if (url.isEmpty()) return;
    const auto key = url + "#home-" + QString::number(button->iconSize().width());
    const auto apply = [key](QToolButton* target, const QPixmap& image) {
        const auto side = target->iconSize().width();
        QPixmap rounded(side, side);
        rounded.fill(Qt::transparent);
        QPainter painter(&rounded);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath clip;
        clip.addRoundedRect(0, 0, side, side, 7, 7);
        painter.setClipPath(clip);
        const auto scaled = image.scaled(side, side, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        painter.drawPixmap((side - scaled.width()) / 2, (side - scaled.height()) / 2, scaled);
        if (target->objectName() == "homeHistoryTrack") {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 190));
            painter.drawEllipse(QRectF(side - 19, side - 19, 17, 17));
            painter.setBrush(Qt::white);
            painter.drawPolygon(QPolygonF{{side - 13.0, side - 15.0}, {side - 6.0, side - 10.5},
                                          {side - 13.0, side - 6.0}});
        }
        painter.end();
        QPixmapCache::insert(key, rounded);
        const auto previous = target->icon().pixmap(rounded.size());
        const auto icon = QIcon(rounded);
        target->setProperty("fallbackIcon", {});
        if (!target->isVisible()) {
            target->setIcon(icon);
            return;
        }
        UiMotion::animate(target, "homeArtwork", 0.0, 1.0, 150,
            [target, previous, rounded](const QVariant& value) {
                target->setIcon(UiMotion::blendIcon(previous, rounded, value.toReal()));
            },
            [target, icon] { target->setIcon(icon); });
    };
    QPixmap cached;
    if (QPixmapCache::find(key, &cached)) {
        button->setIcon(QIcon(cached));
        button->setProperty("fallbackIcon", {});
        return;
    }
    QNetworkRequest request{QUrl(url)};
    request.setTransferTimeout(5000);
    auto* reply = m_images->get(request);
    CoverImage::limitDownload(reply);
    const QPointer<QToolButton> target(button);
    connect(reply, &QNetworkReply::finished, this, [this, reply, target, apply] {
        reply->deleteLater();
        if (!target || reply->error() != QNetworkReply::NoError) return;
        CoverImage::decode(reply->readAll(), this, [target, apply](const QImage& decoded) {
            if (target && !decoded.isNull()) apply(target, QPixmap::fromImage(decoded));
        });
    });
}
