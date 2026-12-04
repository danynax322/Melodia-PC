#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <QWidget>
#include <QLabel>
#include <QToolButton>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QIcon>
#include <QFile>
#include <QHash>
#include <QStringList>
#include <QMouseEvent>
#include <QResizeEvent>
#include <cmath>
#include "PaletteIcon.h"
#include "UiMotion.h"

struct TrackSource {
    QString trackId;
    QString url;
};

struct TrackItemData {
    QString trackId;
    QString title;
    QString artist;
    QString genre;
    QString url;
    QString service;    // "Yandex", "Spotify", "Local"
    QString coverPath;
    QString coverUrl;
    QString albumId;
    QString albumName;
    uint64_t durationMs = 0;
    bool likedYm = false;
    bool likedSp = false;
    QString spotifyUri;
    QHash<QString, TrackSource> sources;

    bool matches(const TrackItemData& other) const {
        if (service == other.service && !trackId.isEmpty() && trackId == other.trackId) return true;
        const auto alternate = sources.constFind(other.service);
        return alternate != sources.cend() && alternate->trackId == other.trackId;
    }
};

class TrackRowWidget : public QWidget {
    Q_OBJECT

public:
    class TrackLabel final : public QLabel {
    public:
        TrackLabel(const QString& text, QWidget* parent) : QLabel(text, parent) {
            setTextFormat(Qt::PlainText);
            setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            setAttribute(Qt::WA_TransparentForMouseEvents);
        }

    protected:
        void paintEvent(QPaintEvent*) override {
            QPainter painter(this);
            painter.setFont(font());
            painter.setPen(palette().color(foregroundRole()));
            painter.drawText(contentsRect(), alignment() | Qt::TextSingleLine,
                             fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
        }
    };

    explicit TrackRowWidget(
        const TrackItemData& data,
        const QColor& accentColor = QColor("#ff8fb1"),
        const QColor& textColor = QColor("#f3eaff"),
        QWidget* parent = nullptr
    ) : QWidget(parent), m_data(data), m_accentColor(accentColor), m_textColor(textColor) {
        setAttribute(Qt::WA_StyledBackground, true);
        setObjectName("trackRowCard");
        setMinimumHeight(56);
        setCursor(Qt::PointingHandCursor);

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(10, 6, 10, 6);
        layout->setSpacing(12);

        m_coverLabel = new QLabel(this);
        m_coverLabel->setFixedSize(44, 44);
        m_coverLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        auto* textLayout = new QVBoxLayout();
        textLayout->setContentsMargins(0, 0, 0, 0);
        textLayout->setSpacing(2);

        m_titleLabel = new TrackLabel(m_data.title, this);
        m_titleLabel->setObjectName("trackRowTitle");
        m_subLabel = new TrackLabel(m_data.artist, this);
        m_subLabel->setObjectName("trackRowSub");
        textLayout->addWidget(m_titleLabel);
        textLayout->addWidget(m_subLabel);

        QString metadata = m_data.albumName;
        if (metadata.isEmpty()) metadata = m_data.genre;
        m_albumLabel = new TrackLabel(metadata, this);
        m_albumLabel->setObjectName("trackRowSub");
        m_albumLabel->setVisible(width() >= 700);

        const QString source = m_data.service == "Yandex" ? tr("Яндекс") :
                               m_data.service == "Local" ? tr("Локально") : m_data.service;
        auto* sourceLabel = new QLabel(source, this);
        sourceLabel->setObjectName("trackRowSource");
        sourceLabel->setAlignment(Qt::AlignCenter);
        sourceLabel->setMinimumWidth(56);
        sourceLabel->setAttribute(Qt::WA_TransparentForMouseEvents);

        const auto seconds = m_data.durationMs / 1000;
        const QString duration = seconds ? QStringLiteral("%1:%2").arg(seconds / 60)
            .arg(seconds % 60, 2, 10, QLatin1Char('0')) : QString{};
        auto* durationLabel = new QLabel(duration, this);
        durationLabel->setObjectName("trackRowSub");
        durationLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        durationLabel->setMinimumWidth(35);
        durationLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        QStringList details{m_data.title, m_data.artist, m_data.albumName, source, duration};
        details.removeAll(QString{});
        setToolTip(details.join(QStringLiteral(" · ")));

        m_downloadBtn = new QToolButton(this);
        m_downloadBtn->setIcon(paletteIcon("assets/icons/download.svg", m_textColor));
        m_downloadBtn->setIconSize(QSize(15, 15));
        m_downloadBtn->setFixedSize(28, 28);
        m_downloadBtn->setCursor(Qt::PointingHandCursor);
        m_downloadBtn->setFocusPolicy(Qt::StrongFocus);
        m_downloadBtn->setObjectName("trackActionBtn");
        m_downloadBtn->setToolTip(tr("Скачать трек"));
        connect(m_downloadBtn, &QToolButton::clicked, this, [this]() {
            emit downloadRequested(m_data);
        });

        m_radioBtn = new QToolButton(this);
        m_radioBtn->setIcon(paletteIcon("assets/icons/radio.svg", m_textColor));
        m_radioBtn->setIconSize(QSize(15, 15));
        m_radioBtn->setFixedSize(28, 28);
        m_radioBtn->setCursor(Qt::PointingHandCursor);
        m_radioBtn->setFocusPolicy(Qt::StrongFocus);
        m_radioBtn->setObjectName("trackActionBtn");
        m_radioBtn->setToolTip(tr("Запустить радио по треку"));
        connect(m_radioBtn, &QToolButton::clicked, this, [this]() {
            emit radioRequested(m_data);
        });

        m_heartBtn = new QToolButton(this);
        m_heartBtn->setIconSize(QSize(15, 15));
        m_heartBtn->setFixedSize(28, 28);
        m_heartBtn->setCursor(Qt::PointingHandCursor);
        m_heartBtn->setFocusPolicy(Qt::StrongFocus);
        m_heartBtn->setObjectName("trackActionBtn");
        m_heartBtn->setContextMenuPolicy(Qt::CustomContextMenu);
        updateHeartVisual();

        connect(m_heartBtn, &QToolButton::clicked, this, [this]() {
            if (m_data.service == "Local") {
                emit heartContextMenuRequested(m_data, m_heartBtn->mapToGlobal(QPoint(0, m_heartBtn->height())));
            } else {
                emit likeClicked(m_data, m_data.service);
            }
        });
        connect(m_heartBtn, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
            emit heartContextMenuRequested(m_data, m_heartBtn->mapToGlobal(pos));
        });

        m_plusBtn = new QToolButton(this);
        m_plusBtn->setIcon(paletteIcon("assets/icons/plus.svg", m_textColor));
        m_plusBtn->setIconSize(QSize(15, 15));
        m_plusBtn->setFixedSize(28, 28);
        m_plusBtn->setCursor(Qt::PointingHandCursor);
        m_plusBtn->setFocusPolicy(Qt::StrongFocus);
        m_plusBtn->setObjectName("trackActionBtn");
        m_plusBtn->setToolTip(tr("Добавить в плейлист"));
        connect(m_plusBtn, &QToolButton::clicked, this, [this]() {
            emit addToPlaylistMenuRequested(m_data, m_plusBtn->mapToGlobal(QPoint(0, m_plusBtn->height())));
        });

        layout->addWidget(m_coverLabel);
        layout->addLayout(textLayout, 5);
        layout->addWidget(m_albumLabel, 3);
        layout->addWidget(sourceLabel);
        layout->addWidget(durationLabel);
        auto* actions = new QHBoxLayout;
        actions->setSpacing(2);
        actions->addWidget(m_heartBtn);
        actions->addWidget(m_plusBtn);
        actions->addWidget(m_radioBtn);
        actions->addWidget(m_downloadBtn);
        layout->addLayout(actions);


        buildPlaceholderCover();
        applyStateVisuals();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        const bool showAlbum = event->size().width() >= 700;
        if (m_albumLabel) m_albumLabel->setVisible(showAlbum);
    }

public:
    const TrackItemData& trackData() const { return m_data; }
    bool isCurrentTrack() const { return m_isCurrent; }
    bool isCoverReady() const { return m_coverLoaded; }

    void setCoverPixmap(const QPixmap& px, const QString& cachedFilePath = QString(), bool animated = false) {
        if (px.isNull()) return;
        if (!cachedFilePath.isEmpty()) {
            m_data.coverPath = cachedFilePath;
        }
        m_baseCover = px.scaled(44, 44, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        m_coverLoaded = true;
        renderCoverWithOverlay();
        if (animated) UiMotion::fadeIn(m_coverLabel, 150, 0.5);
    }

    void tryLoadLocalCoverNow() {
        if (m_coverLoaded) return;
        if (!m_data.coverPath.isEmpty() && QFile::exists(m_data.coverPath)) {
            QPixmap src(m_data.coverPath);
            if (!src.isNull()) {
                m_baseCover = src.scaled(44, 44, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                m_coverLoaded = true;
                renderCoverWithOverlay();
            }
        }
    }

    void setLikedState(bool likedYm, bool likedSp) {
        m_data.likedYm = likedYm;
        m_data.likedSp = likedSp;
        updateHeartVisual();
    }

    void setPlaybackState(
        bool isCurrent,
        bool isPaused,
        const QColor& accentColor,
        const QColor& textColor
    ) {
        if (isCurrent == m_isCurrent && isPaused == m_isPaused &&
            accentColor == m_accentColor && textColor == m_textColor) return;
        const bool recolorIcons = textColor != m_textColor;
        m_isCurrent = isCurrent;
        m_isPaused = isPaused;
        m_accentColor = accentColor;
        m_textColor = textColor;
        if (recolorIcons) {
            m_downloadBtn->setIcon(paletteIcon("assets/icons/download.svg", m_textColor));
            m_radioBtn->setIcon(paletteIcon("assets/icons/radio.svg", m_textColor));
            m_plusBtn->setIcon(paletteIcon("assets/icons/plus.svg", m_textColor));
            updateHeartVisual();
        }
        applyStateVisuals();
    }

    void setEqualizerPhase(float phase) {
        if (!m_isCurrent) return;
        m_eqPhase = phase;
        renderCoverWithOverlay();
    }

signals:
    void playbackRequested();
    void likeClicked(const TrackItemData& track, const QString& targetService);
    void heartContextMenuRequested(const TrackItemData& track, const QPoint& globalPos);
    void addToPlaylistMenuRequested(const TrackItemData& track, const QPoint& globalPos);
    void radioRequested(const TrackItemData& track);
    void downloadRequested(const TrackItemData& track);

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) event->accept();
        else QWidget::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint())) {
            event->accept();
            emit playbackRequested();
        } else {
            QWidget::mouseReleaseEvent(event);
        }
    }

private:
    void buildPlaceholderCover() {
        m_baseCover = QPixmap(44, 44);
        m_baseCover.fill(Qt::transparent);
        QPainter p(&m_baseCover);
        p.setRenderHint(QPainter::Antialiasing);
        QColor tint = (m_data.service == "Yandex")
            ? QColor("#ffb454")
            : (m_data.service == "Spotify" ? QColor("#ff8fb1") : m_accentColor);
        p.fillRect(0, 0, 44, 44, QColor(tint.red(), tint.green(), tint.blue(), 42));
        p.setPen(tint);
        QFont f = p.font();
        f.setPointSize(15);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRect(0, 0, 44, 44), Qt::AlignCenter, "♪");
    }

    void applyStateVisuals() {
        QColor subCol = m_textColor;
        subCol.setAlpha(165);
        m_subLabel->setStyleSheet(QString("color: rgba(%1,%2,%3,%4); ")
            .arg(subCol.red()).arg(subCol.green()).arg(subCol.blue()).arg(subCol.alpha()));

        if (m_isCurrent) {
            m_titleLabel->setStyleSheet(QString("color: %1; font-weight: 700;").arg(m_textColor.name()));
            setStyleSheet(QString(
                "QWidget#trackRowCard { "
                "  background-color: rgba(%1, %2, %3, 38); "
                "  border-left: 2px solid rgba(%1, %2, %3, 155); "
                "  border-radius: 8px; "
                "}"
            ).arg(m_accentColor.red()).arg(m_accentColor.green()).arg(m_accentColor.blue()));
        } else {
            m_titleLabel->setStyleSheet(QString("color: %1; font-weight: 600;").arg(m_textColor.name()));
            setStyleSheet("");
        }

        renderCoverWithOverlay();
    }

    void renderCoverWithOverlay() {
        QPixmap rounded(44, 44);
        rounded.fill(Qt::transparent);
        QPainter p(&rounded);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);

        QPainterPath clip;
        clip.addRoundedRect(0, 0, 44, 44, 7, 7);
        p.setClipPath(clip);
        p.drawPixmap(0, 0, m_baseCover);

        if (m_isCurrent) {
            p.fillRect(0, 0, 44, 44, QColor(0, 0, 0, 135));
            p.setPen(Qt::NoPen);
            p.setBrush(m_accentColor);

            int h1 = 8, h2 = 8, h3 = 8;
            if (!m_isPaused) {
                h1 = 8 + static_cast<int>(16.0f * std::abs(std::sin(m_eqPhase * 1.1f)));
                h2 = 8 + static_cast<int>(18.0f * std::abs(std::cos(m_eqPhase * 1.45f + 0.8f)));
                h3 = 8 + static_cast<int>(15.0f * std::abs(std::sin(m_eqPhase * 1.3f + 1.9f)));
            }
            p.drawRoundedRect(12, 33 - h1, 3, h1, 1.5, 1.5);
            p.drawRoundedRect(20, 33 - h2, 3, h2, 1.5, 1.5);
            p.drawRoundedRect(28, 33 - h3, 3, h3, 1.5, 1.5);
        }

        p.setClipping(false);
        QColor ringColor = m_isCurrent
            ? m_accentColor
            : QColor(m_textColor.red(), m_textColor.green(), m_textColor.blue(), 30);
        p.setPen(QPen(ringColor, m_isCurrent ? 1.5 : 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(0.5, 0.5, 43, 43, 7, 7);

        m_coverLabel->setPixmap(rounded);
    }

    void updateHeartVisual() {
        if (m_data.likedYm && m_data.likedSp) {
            m_heartBtn->setIcon(QIcon("assets/icons/heart_both.svg"));
            m_heartBtn->setToolTip("В «Мне нравится» обоих сервисов (Яндекс + Spotify)\nПКМ — управление сервисами");
        } else if (m_data.likedYm) {
            m_heartBtn->setIcon(QIcon("assets/icons/heart_ym.svg"));
            m_heartBtn->setToolTip("В «Мне нравится» (Яндекс Музыка)\nЛКМ — переключить | ПКМ — выбрать сервис");
        } else if (m_data.likedSp) {
            m_heartBtn->setIcon(QIcon("assets/icons/heart_sp.svg"));
            m_heartBtn->setToolTip("В «Любимые треки» (Spotify)\nЛКМ — переключить | ПКМ — выбрать сервис");
        } else {
            m_heartBtn->setIcon(paletteIcon("assets/icons/heart_outline.svg", m_textColor));
            m_heartBtn->setToolTip("Добавить в «Мне нравится»\nЛКМ — в сервис трека | ПКМ — выбрать Яндекс или Spotify");
        }
    }

    TrackItemData m_data;
    QPixmap m_baseCover;
    bool m_coverLoaded = false;
    bool m_isCurrent = false;
    bool m_isPaused = false;
    float m_eqPhase = 0.0f;
    QColor m_accentColor = QColor("#ff8fb1");
    QColor m_textColor = QColor("#f3eaff");

    QLabel* m_coverLabel = nullptr;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_albumLabel = nullptr;
    QLabel* m_subLabel = nullptr;
    QToolButton* m_downloadBtn = nullptr;
    QToolButton* m_radioBtn = nullptr;
    QToolButton* m_heartBtn = nullptr;
    QToolButton* m_plusBtn = nullptr;
};
