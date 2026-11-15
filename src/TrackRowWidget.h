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
#include <cmath>

struct TrackItemData {
    QString trackId;
    QString title;
    QString artist;
    QString genre;
    QString url;
    QString service;    // "Yandex", "Spotify", "Local"
    QString coverPath;
    QString coverUrl;
    uint64_t durationMs = 0;
    bool likedYm = false;
    bool likedSp = false;
};

class TrackRowWidget : public QWidget {
    Q_OBJECT

public:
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

        QString badgeText = (m_data.service == "Yandex")
            ? "[YM]"
            : (m_data.service == "Spotify" ? "[SP]" : "[LOC]");

        m_titleLabel = new QLabel(m_data.title, this);
        m_titleLabel->setObjectName("trackRowTitle");
        m_titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        QString subText = m_data.artist;
        if (!m_data.genre.isEmpty()) {
            subText += QString("  •  %1  •  %2").arg(badgeText, m_data.genre);
        } else {
            subText += QString("  •  %1").arg(badgeText);
        }
        m_subLabel = new QLabel(subText, this);
        m_subLabel->setObjectName("trackRowSub");
        m_subLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        textLayout->addWidget(m_titleLabel);
        textLayout->addWidget(m_subLabel);

        m_radioBtn = new QToolButton(this);
        m_radioBtn->setIcon(QIcon("assets/icons/radio.svg"));
        m_radioBtn->setIconSize(QSize(16, 16));
        m_radioBtn->setFixedSize(30, 30);
        m_radioBtn->setCursor(Qt::PointingHandCursor);
        m_radioBtn->setObjectName("trackActionBtn");
        m_radioBtn->setToolTip("Запустить радио по этому треку");
        connect(m_radioBtn, &QToolButton::clicked, this, [this]() {
            emit radioRequested(m_data);
        });

        m_heartBtn = new QToolButton(this);
        m_heartBtn->setIconSize(QSize(16, 16));
        m_heartBtn->setFixedSize(30, 30);
        m_heartBtn->setCursor(Qt::PointingHandCursor);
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
        m_plusBtn->setIcon(QIcon("assets/icons/plus.svg"));
        m_plusBtn->setIconSize(QSize(16, 16));
        m_plusBtn->setFixedSize(30, 30);
        m_plusBtn->setCursor(Qt::PointingHandCursor);
        m_plusBtn->setObjectName("trackActionBtn");
        m_plusBtn->setToolTip("Добавить в плейлист (Яндекс Музыка / Spotify)...");
        connect(m_plusBtn, &QToolButton::clicked, this, [this]() {
            emit addToPlaylistMenuRequested(m_data, m_plusBtn->mapToGlobal(QPoint(0, m_plusBtn->height())));
        });

        layout->addWidget(m_coverLabel);
        layout->addLayout(textLayout, 1);
        layout->addWidget(m_radioBtn);
        layout->addWidget(m_heartBtn);
        layout->addWidget(m_plusBtn);

        loadBaseCover();
        applyStateVisuals();
    }

    const TrackItemData& trackData() const { return m_data; }
    bool isCurrentTrack() const { return m_isCurrent; }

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
        m_isCurrent = isCurrent;
        m_isPaused = isPaused;
        m_accentColor = accentColor;
        m_textColor = textColor;
        applyStateVisuals();
    }

    void setEqualizerPhase(float phase) {
        if (!m_isCurrent) return;
        m_eqPhase = phase;
        renderCoverWithOverlay();
    }

signals:
    void likeClicked(const TrackItemData& track, const QString& targetService);
    void heartContextMenuRequested(const TrackItemData& track, const QPoint& globalPos);
    void addToPlaylistMenuRequested(const TrackItemData& track, const QPoint& globalPos);
    void radioRequested(const TrackItemData& track);

private:
    void loadBaseCover() {
        QString path = m_data.coverPath;
        if (!path.isEmpty() && QFile::exists(path)) {
            QPixmap src(path);
            if (!src.isNull()) {
                m_baseCover = src.scaled(44, 44, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                return;
            }
        }
        m_baseCover = QPixmap(44, 44);
        m_baseCover.fill(Qt::transparent);
        QPainter p(&m_baseCover);
        p.setRenderHint(QPainter::Antialiasing);
        QColor tint = (m_data.service == "Yandex")
            ? QColor("#ffb454")
            : (m_data.service == "Spotify" ? QColor("#ff8fb1") : m_accentColor);
        p.fillRect(0, 0, 44, 44, QColor(tint.red(), tint.green(), tint.blue(), 45));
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
        m_subLabel->setStyleSheet(QString("color: rgba(%1,%2,%3,%4); font-size: 12px;")
            .arg(subCol.red()).arg(subCol.green()).arg(subCol.blue()).arg(subCol.alpha()));

        if (m_isCurrent) {
            m_titleLabel->setStyleSheet(QString("color: %1; font-weight: 800; font-size: 13.5px;").arg(m_accentColor.name()));
            setStyleSheet(QString(
                "QWidget#trackRowCard { "
                "  background-color: rgba(%1, %2, %3, 38); "
                "  border: 1px solid rgba(%1, %2, %3, 95); "
                "  border-radius: 8px; "
                "}"
            ).arg(m_accentColor.red()).arg(m_accentColor.green()).arg(m_accentColor.blue()));
        } else {
            m_titleLabel->setStyleSheet(QString("color: %1; font-weight: 700; font-size: 13.5px;").arg(m_textColor.name()));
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
            m_heartBtn->setIcon(QIcon("assets/icons/heart_outline.svg"));
            m_heartBtn->setToolTip("Добавить в «Мне нравится»\nЛКМ — в сервис трека | ПКМ — выбрать Яндекс или Spotify");
        }
    }

    TrackItemData m_data;
    QPixmap m_baseCover;
    bool m_isCurrent = false;
    bool m_isPaused = false;
    float m_eqPhase = 0.0f;
    QColor m_accentColor = QColor("#ff8fb1");
    QColor m_textColor = QColor("#f3eaff");

    QLabel* m_coverLabel = nullptr;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_subLabel = nullptr;
    QToolButton* m_radioBtn = nullptr;
    QToolButton* m_heartBtn = nullptr;
    QToolButton* m_plusBtn = nullptr;
};
