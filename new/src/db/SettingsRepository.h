#pragma once

#include <QMap>
#include <QSqlDatabase>
#include <QString>

class SettingsRepository
{
public:
    explicit SettingsRepository(QSqlDatabase database);

    QString value(const QString &key, const QString &defaultValue = QString()) const;
    int intValue(const QString &key, int defaultValue = 0) const;
    bool setValue(const QString &key, const QString &value);
    QMap<QString, QString> all() const;
    QString lastError() const;

private:
    QSqlDatabase m_database;
    mutable QString m_lastError;
};
