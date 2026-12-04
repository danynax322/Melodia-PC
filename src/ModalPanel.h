#pragma once

#include <QDialog>
#include <QLineEdit>
#include <QPointer>
#include <optional>

class QLabel;

class ModalPanel final : public QDialog {
public:
    explicit ModalPanel(QWidget* owner);
    ~ModalPanel() override;
    void setVisible(bool visible) override;

    static QString getText(QWidget* owner, const QString& title, const QString& prompt,
                           QLineEdit::EchoMode mode = QLineEdit::Normal, const QString& value = {},
                           bool* accepted = nullptr);
    static std::optional<QPair<QString, QString>> credentials(
        QWidget* owner, const QString& title, const QString& tokenPrompt, const QString& idPrompt,
        const QString& token = {}, const QString& id = {}, bool requireId = true);
    static bool confirm(QWidget* owner, const QString& title, const QString& message);
    static void notify(QWidget* owner, const QString& title, const QString& message);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    bool focusNextPrevChild(bool next) override;

private:
    QPointer<QWidget> m_host;
    QPointer<QWidget> m_overlay;
    QPointer<QWidget> m_previousFocus;
    QLabel* m_title = nullptr;
};
