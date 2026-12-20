#include "db/SettingsRepository.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <utility>

SettingsRepository::SettingsRepository(QSqlDatabase database)
    : m_database(std::move(database))
{
}

QString SettingsRepository::value(const QString &key, const QString &defaultValue) const
{
    QSqlQuery query(m_database);
    query.prepare("SELECT 值 FROM 设置 WHERE 分类 = :key");
    query.bindValue(":key", key);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return defaultValue;
    }

    if (!query.next()) {
        return defaultValue;
    }

    return query.value(0).toString();
}

int SettingsRepository::intValue(const QString &key, int defaultValue) const
{
    bool ok = false;
    const int parsed = value(key).toInt(&ok);
    return ok ? parsed : defaultValue;
}

bool SettingsRepository::setValue(const QString &key, const QString &value)
{
    QSqlQuery query(m_database);
    query.prepare("INSERT INTO 设置 (分类, 值) VALUES (:key, :value) "
                  "ON CONFLICT(分类) DO UPDATE SET 值 = excluded.值");
    query.bindValue(":key", key);
    query.bindValue(":value", value);

    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return false;
    }

    return true;
}

QMap<QString, QString> SettingsRepository::all() const
{
    QMap<QString, QString> result;
    QSqlQuery query(m_database);
    if (!query.exec("SELECT 分类, 值 FROM 设置 ORDER BY 分类")) {
        m_lastError = query.lastError().text();
        return result;
    }

    while (query.next()) {
        result.insert(query.value(0).toString(), query.value(1).toString());
    }

    return result;
}

QString SettingsRepository::lastError() const
{
    return m_lastError;
}
