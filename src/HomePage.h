#pragma once

#include <QScrollArea>
#include <QVariantMap>

#include "TrackRowWidget.h"

class QGridLayout;
class QVBoxLayout;
class QNetworkAccessManager;
class QToolButton;

class HomePage final : public QScrollArea {
    Q_OBJECT

public:
    explicit HomePage(QWidget* parent);
    void setIconColor(const QColor& color);
    void setNickname(const QString& nickname);
    void recordPlayback(const TrackItemData& track);

signals:
    void openService(const QString& service);
    void openAlbum(const QVariantMap& album);
    void playRecent(const QList<TrackItemData>& tracks, int index);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void updateGreeting();
    void showHistory();
    void arrangeHistory();
    void loadCover(QToolButton* button, const QString& url);

    QString m_nickname;
    QColor m_iconColor = Qt::white;
    QList<TrackItemData> m_history;
    QWidget* m_content = nullptr;
    QLabel* m_greeting = nullptr;
    QGridLayout* m_albums = nullptr;
    QGridLayout* m_recent = nullptr;
    QNetworkAccessManager* m_images = nullptr;
    QList<QToolButton*> m_albumCards;
    QList<QToolButton*> m_trackCards;
    bool m_historyDirty = true;
    int m_albumColumns = 4;
    int m_columns = 2;
};
