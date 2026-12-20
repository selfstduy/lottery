#include "db/DatabaseManager.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QList>
#include <QPair>
#include <QUuid>

DatabaseManager::DatabaseManager()
    : m_connectionName(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
}

DatabaseManager::~DatabaseManager()
{
    if (QSqlDatabase::contains(m_connectionName)) {
        QSqlDatabase db = QSqlDatabase::database(m_connectionName);
        db.close();
        db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

bool DatabaseManager::open(const QString &databasePath)
{
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", m_connectionName);
    db.setDatabaseName(databasePath);

    if (!db.open()) {
        m_lastError = db.lastError().text();
        return false;
    }

    return initializeSchema();
}

QSqlDatabase DatabaseManager::database() const
{
    return QSqlDatabase::database(m_connectionName);
}

QString DatabaseManager::lastError() const
{
    return m_lastError;
}

bool DatabaseManager::initializeSchema()
{
    if (!execute("CREATE TABLE IF NOT EXISTS 设置 (分类 VarChar PRIMARY KEY, 值 VarChar)")) {
        return false;
    }

    if (!execute("CREATE TABLE IF NOT EXISTS 号码比对 ("
                 "号码 VarChar PRIMARY KEY,"
                 "流水号 VarChar,"
                 "赔付金额 INT DEFAULT 0,"
                 "单选 INT DEFAULT 0,"
                 "组三复式 INT DEFAULT 0,"
                 "组六复式 INT DEFAULT 0,"
                 "单选单复式 INT DEFAULT 0,"
                 "单选双复式 INT DEFAULT 0,"
                 "复式 INT DEFAULT 0,"
                 "单选全胆拖 INT DEFAULT 0,"
                 "组选全胆拖 INT DEFAULT 0,"
                 "组三胆拖 INT DEFAULT 0,"
                 "组六胆拖 INT DEFAULT 0,"
                 "组三单选胆拖 INT DEFAULT 0,"
                 "组六单选胆拖 INT DEFAULT 0,"
                 "组选 INT DEFAULT 0,"
                 "一D INT DEFAULT 0,"
                 "二D INT DEFAULT 0,"
                 "猜2D INT DEFAULT 0,"
                 "ID VarChar)")) {
        return false;
    }

    if (!execute("CREATE INDEX IF NOT EXISTS 赔付金额索引 ON 号码比对 (赔付金额)")) {
        return false;
    }

    const QList<QPair<QString, QString>> defaults = {
        {"自定义单选", "1040"},
        {"自定义组三", "364"},
        {"自定义组六", "173"},
        {"单票满", "0"},
        {"打印宽度", "803"},
        {"打印右偏移", "0"},
        {"打印顶偏移", "0"},
        {"活动", ""},
        {"地址", ""},
        {"清除玩法", "0"},
        {"数量默认1", "0"},
        {"预警开关", "0"},
        {"预警值", "0"},
        {"服务器地址", "http://127.0.0.1:8000/ASA"}
    };

    for (const auto &item : defaults) {
        if (!ensureDefaultSetting(item.first, item.second)) {
            return false;
        }
    }

    return true;
}

bool DatabaseManager::ensureDefaultSetting(const QString &key, const QString &value)
{
    QSqlQuery query(database());
    query.prepare("INSERT OR IGNORE INTO 设置 (分类, 值) VALUES (:key, :value)");
    query.bindValue(":key", key);
    query.bindValue(":value", value);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::execute(const QString &sql)
{
    QSqlQuery query(database());
    if (!query.exec(sql)) {
        m_lastError = query.lastError().text();
        return false;
    }
    return true;
}
