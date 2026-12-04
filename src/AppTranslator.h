#pragma once

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QSettings>
#include <QTranslator>

class AppTranslator final : public QTranslator {
public:
    AppTranslator() {
        const auto choice = preference();
        if (choice == "ru" || (choice == "system" && QLocale::system().language() == QLocale::Russian)) return;
        QFile translations("assets/i18n/en.json");
        if (translations.open(QIODevice::ReadOnly)) {
            m_strings = QJsonDocument::fromJson(translations.readAll()).object();
        }
    }

    bool isEmpty() const override { return m_strings.isEmpty(); }
    QString translate(const char*, const char* text, const char*, int) const override {
        return m_strings.value(QString::fromUtf8(text)).toString();
    }

    static QString preference() {
        const auto value = QSettings("Melodia", "Melodia").value("interface/language", "system").toString();
        return value == "ru" || value == "en" ? value : QStringLiteral("system");
    }

    static void setPreference(const QString& value) {
        QSettings("Melodia", "Melodia").setValue("interface/language", value);
    }

private:
    QJsonObject m_strings;
};
