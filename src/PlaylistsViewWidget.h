#pragma once
#include <QMenu>
#include <QToolButton>

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QListWidget>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QFile>
#include <QList>
#include "TrackRowWidget.h"

struct PlaylistCardData {
    QString id;
    QString remoteId;
    QString title;
    QString author;
    int trackCount = 0;
    QString coverUrl;
    QString coverPath;
    QString service; // "Yandex", "Spotify", "Local"
};

class PlaylistCardRow : public QWidget {
    Q_OBJECT
public:
    explicit PlaylistCardRow(
        const PlaylistCardData& data,
        bool showCovers,
        const QColor& accentColor,
        const QColor& textColor,
        QWidget* parent = nullptr
    ) : QWidget(parent), m_data(data) {
        setAttribute(Qt::WA_StyledBackground, true);
        setObjectName("playlistTile");
        setMinimumHeight(showCovers ? 50 : 42);
        setCursor(Qt::PointingHandCursor);

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(10, 6, 10, 6);
        row->setSpacing(10);

        if (showCovers) {
            auto* covLbl = new QLabel(this);
            covLbl->setFixedSize(36, 36);
            covLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            covLbl->setPixmap(buildMutedCoverPixmap(data, accentColor));
            row->addWidget(covLbl);
        }

        auto* col = new QVBoxLayout();
        col->setContentsMargins(0, 0, 0, 0);
        col->setSpacing(1);

        const int textWidth = showCovers ? 128 : 166;
        const QFontMetrics metrics(font());
        setToolTip(data.title);
        auto* titleLbl = new QLabel(metrics.elidedText(data.title, Qt::ElideRight, textWidth), this);
        titleLbl->setTextFormat(Qt::PlainText);
        titleLbl->setStyleSheet(QString("color: %1; font-weight: 700; font-size: 13px;").arg(textColor.name()));
        titleLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        QString countText = (data.trackCount > 0) ? QString(" • %1 треков").arg(data.trackCount) : "";
        auto* subLbl = new QLabel(metrics.elidedText(data.author + countText, Qt::ElideRight, textWidth), this);
        subLbl->setTextFormat(Qt::PlainText);
        subLbl->setStyleSheet(QString("color: rgba(%1,%2,%3,155); font-size: 11px;")
            .arg(textColor.red()).arg(textColor.green()).arg(textColor.blue()));
        subLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        col->addWidget(titleLbl);
        col->addWidget(subLbl);

        row->addLayout(col, 1);
    }

    const PlaylistCardData& playlistData() const { return m_data; }

signals:
    void openRequested();

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) event->accept();
        else QWidget::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint())) {
            event->accept();
            emit openRequested();
        } else {
            QWidget::mouseReleaseEvent(event);
        }
    }

public:

    static QPixmap buildMutedCoverPixmap(const PlaylistCardData& d, const QColor& accentColor) {
        QPixmap out(36, 36);
        out.fill(Qt::transparent);

        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);

        QPainterPath clip;
        clip.addRoundedRect(0, 0, 36, 36, 8, 8);
        p.setClipPath(clip);

        QPixmap src;
        if (!d.coverPath.isEmpty() && QFile::exists(d.coverPath)) {
            src.load(d.coverPath);
        }

        if (!src.isNull()) {
            p.drawPixmap(0, 0, src.scaled(36, 36, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
            p.fillRect(0, 0, 36, 36, QColor(12, 10, 20, 75));
        } else {
            QColor tint = (d.service == "Yandex")
                ? QColor("#ffb454")
                : (d.service == "Spotify" ? QColor("#ff8fb1") : accentColor);
            p.fillRect(0, 0, 36, 36, QColor(tint.red(), tint.green(), tint.blue(), 42));
            p.setPen(tint);
            QFont f = p.font();
            f.setPointSize(13);
            f.setBold(true);
            p.setFont(f);
            p.drawText(QRect(0, 0, 36, 36), Qt::AlignCenter, "♫");
        }

        p.setClipping(false);
        p.setPen(QPen(QColor(255, 255, 255, 26), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(0.5, 0.5, 35, 35, 8, 8);
        return out;
    }

private:
    PlaylistCardData m_data;
};

class PlaylistsViewWidget : public QWidget {
    Q_OBJECT
public:
    explicit PlaylistsViewWidget(QWidget* parent = nullptr) : QWidget(parent) {
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(10);

        auto* searchRow = new QHBoxLayout();
        searchRow->setSpacing(8);

        m_searchInput = new QLineEdit(this);
        m_searchInput->setObjectName("minimalSearchInput");
        m_searchInput->setPlaceholderText("Поиск плейлистов или ссылка Spotify");
        m_searchInput->setClearButtonEnabled(true);

        m_searchBtn = new QPushButton("Найти / Открыть", this);
        m_searchBtn->setObjectName("accentPrimaryBtn");
        m_searchBtn->setCursor(Qt::PointingHandCursor);

        m_resetBtn = new QPushButton("Мои плейлисты", this);
        m_resetBtn->setCursor(Qt::PointingHandCursor);

        connect(m_searchInput, &QLineEdit::returnPressed, this, [this]() {
            emit searchPlaylistsRequested(m_searchInput->text().trimmed());
        });
        connect(m_searchBtn, &QPushButton::clicked, this, [this]() {
            emit searchPlaylistsRequested(m_searchInput->text().trimmed());
        });
        connect(m_resetBtn, &QPushButton::clicked, this, [this]() {
            m_searchInput->clear();
            emit reloadAllPlaylistsRequested();
        });

        searchRow->addWidget(m_searchInput, 1);
        searchRow->addWidget(m_searchBtn);
        searchRow->addWidget(m_resetBtn);
        auto* libraryButton = new QToolButton(this);
        libraryButton->setText("Медиатека");
        libraryButton->setObjectName("libraryMenuButton");
        libraryButton->setPopupMode(QToolButton::InstantPopup);
        auto* libraryMenu = new QMenu(libraryButton);
        libraryMenu->addAction("Импортировать ссылку Spotify…", this, &PlaylistsViewWidget::spotifyImportRequested);
        libraryMenu->addAction("Обновить медиатеку Spotify", this, &PlaylistsViewWidget::spotifySyncRequested);
        libraryButton->setMenu(libraryMenu);
        searchRow->addWidget(libraryButton);


        m_playlistActionsBar = new QWidget(this);
        auto* actLayout = new QHBoxLayout(m_playlistActionsBar);
        actLayout->setContentsMargins(0, 0, 0, 0);
        actLayout->setSpacing(8);

        m_selectedTitleLabel = new QLabel("Выберите плейлист из списка ниже", this);
        m_selectedTitleLabel->setObjectName("sectionSubHeader");

        m_btnPlayAll = new QPushButton("▶ Открыть треки", this);
        m_btnPlayAll->setCursor(Qt::PointingHandCursor);

        m_btnDownloadPlaylist = new QPushButton("⬇ Скачать весь плейлист", this);
        m_btnDownloadPlaylist->setObjectName("accentPrimaryBtn");
        m_btnDownloadPlaylist->setCursor(Qt::PointingHandCursor);

        connect(m_btnPlayAll, &QPushButton::clicked, this, [this]() {
            if (m_hasSelected) emit openPlaylistTracksRequested(m_selectedPlaylist);
        });
        connect(m_btnDownloadPlaylist, &QPushButton::clicked, this, [this]() {
            if (m_hasSelected) emit downloadEntirePlaylistRequested(m_selectedPlaylist);
        });

        actLayout->addWidget(m_selectedTitleLabel, 1);
        actLayout->addWidget(m_btnPlayAll);
        actLayout->addWidget(m_btnDownloadPlaylist);
        m_playlistActionsBar->hide();

        m_playlistsList = new QListWidget(this);
        m_playlistsList->setObjectName("playlistBrowserList");
        m_playlistsList->setViewMode(QListView::IconMode);
        m_playlistsList->setFlow(QListView::LeftToRight);
        m_playlistsList->setWrapping(true);
        m_playlistsList->setMovement(QListView::Static);
        m_playlistsList->setResizeMode(QListView::Adjust);
        m_playlistsList->setSpacing(4);
        connect(m_playlistsList, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
            if (auto* tile = qobject_cast<PlaylistCardRow*>(m_playlistsList->itemWidget(item))) {
                openPlaylist(tile->playlistData());
            }
        });

        root->addLayout(searchRow);
        root->addWidget(m_playlistActionsBar);
        root->addWidget(m_playlistsList, 1);
    }

    void setPlaylists(
        const QList<PlaylistCardData>& items,
        bool showCovers,
        const QColor& accentColor,
        const QColor& textColor
    ) {
        m_playlistsList->setUpdatesEnabled(false);
        m_playlistsList->clear();
        for (const auto& d : items) {
            auto* item = new QListWidgetItem;
            item->setSizeHint(QSize(200, showCovers ? 56 : 48));
            auto* rowW = new PlaylistCardRow(d, showCovers, accentColor, textColor, m_playlistsList);
            m_playlistsList->addItem(item);
            m_playlistsList->setItemWidget(item, rowW);
            connect(rowW, &PlaylistCardRow::openRequested, this, [this, item, rowW] {
                m_playlistsList->setCurrentItem(item);
                openPlaylist(rowW->playlistData());
            });
        }
        m_playlistsList->setUpdatesEnabled(true);
    }

signals:
    void spotifySyncRequested();
    void spotifyImportRequested();
    void searchPlaylistsRequested(const QString& queryOrUrl);
    void reloadAllPlaylistsRequested();
    void openPlaylistTracksRequested(const PlaylistCardData& playlist);
    void downloadEntirePlaylistRequested(const PlaylistCardData& playlist);

private:
    void openPlaylist(const PlaylistCardData& data) {
        m_selectedPlaylist = data;
        m_hasSelected = true;
        m_selectedTitleLabel->setText(data.title);
        m_playlistActionsBar->show();
        emit openPlaylistTracksRequested(m_selectedPlaylist);
    }

    QLineEdit* m_searchInput = nullptr;
    QPushButton* m_searchBtn = nullptr;
    QPushButton* m_resetBtn = nullptr;
    QWidget* m_playlistActionsBar = nullptr;
    QLabel* m_selectedTitleLabel = nullptr;
    QPushButton* m_btnPlayAll = nullptr;
    QPushButton* m_btnDownloadPlaylist = nullptr;
    QListWidget* m_playlistsList = nullptr;

    PlaylistCardData m_selectedPlaylist;
    bool m_hasSelected = false;
};
