#pragma once

#include <QDialog>
#include <QList>
#include <QPointer>
#include <array>

class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QShowEvent;
class QAbstractAnimation;

class Onboarding final : public QDialog {
    Q_OBJECT

public:
    explicit Onboarding(const QString& nickname, const QString& avatarPath, QWidget* parent);
    void spotifyStatus(const QString& status, bool pending, bool authorized);
    void yandexStatus(bool authorized);
    void cloudStatus(bool restored, const QString& status);

signals:
    void profileChanged(const QString& nickname, const QString& avatarPath);
    void spotifyConnect(const QString& key);
    void yandexConnect(const QString& token);
    void githubRestore(const QString& token, const QString& gistId);
    void discordConfigure(const QString& clientId);

private:
    void showEvent(QShowEvent* event) override;
    void setStage(int stage);
    void animateStage(bool initial);
    void updateAvatar();
    void refreshText();
    void chooseAvatar();
    void restoreProfile();
    void connectService(int service);

    QStackedWidget* m_pages = nullptr;
    std::array<QLabel*, 3> m_titles{};
    std::array<QLabel*, 3> m_captions{};
    std::array<QLabel*, 4> m_states{};
    std::array<QLabel*, 4> m_notes{};
    std::array<QPushButton*, 4> m_connect{};
    std::array<QPushButton*, 2> m_language{};
    std::array<QLabel*, 3> m_progress{};
    std::array<QList<QWidget*>, 3> m_stageElements;
    QPointer<QAbstractAnimation> m_stageAnimation;
    QLabel* m_nicknameLabel = nullptr;
    QPushButton* m_minimize = nullptr;
    QPushButton* m_close = nullptr;
    QPushButton* m_back = nullptr;
    QPushButton* m_next = nullptr;
    QPushButton* m_restore = nullptr;
    QPushButton* m_avatarButton = nullptr;
    QLineEdit* m_nickname = nullptr;
    QString m_avatarPath;
    bool m_firstShow = true;
    bool m_cloudBusy = false;
    bool m_english = false;
    bool m_spotify = false;
    bool m_yandex = false;
    bool m_discord = false;
    bool m_cloud = false;
    bool m_spotifyBusy = false;
    bool m_yandexBusy = false;
    bool m_yandexAttempted = false;
    QString m_spotifyMessage;
    QString m_cloudMessage;
};
