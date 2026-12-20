#pragma once

#include <QSqlDatabase>
#include <QString>

class DatabaseManager
{
public:
    DatabaseManager();
    ~DatabaseManager();

    bool open(const QString &databasePath);
    QSqlDatabase database() const;
    QString lastError() const;

private:
    bool initializeSchema();
    bool ensureDefaultSetting(const QString &key, const QString &value);
    bool execute(const QString &sql);

    QString m_connectionName;
    QString m_lastError;
};
