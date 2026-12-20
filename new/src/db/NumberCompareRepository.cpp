#include "db/NumberCompareRepository.h"

#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <utility>

namespace {

const QSet<QString> kSupportedPlayColumns = {
    "单选",
    "组三复式",
    "组六复式",
    "单选单复式",
    "单选双复式",
    "复式",
    "单选全胆拖",
    "组选全胆拖",
    "组三胆拖",
    "组六胆拖",
    "组三单选胆拖",
    "组六单选胆拖",
    "组选",
    "一D",
    "二D",
    "猜2D"
};

QString playColumnOrDefault(const QString &playType)
{
    return kSupportedPlayColumns.contains(playType) ? playType : QStringLiteral("单选");
}

} // namespace

NumberCompareRepository::NumberCompareRepository(QSqlDatabase database)
    : m_database(std::move(database))
{
}

bool NumberCompareRepository::clear()
{
    QSqlQuery query(m_database);
    if (!query.exec("DELETE FROM 号码比对")) {
        m_lastError = query.lastError().text();
        return false;
    }
    return true;
}

bool NumberCompareRepository::upsert(const NumberCompareRecord &record)
{
    const QString playColumn = playColumnOrDefault(record.playType);
    const QString sql = QString(
        "INSERT INTO 号码比对 (号码, 流水号, 赔付金额, %1, ID) "
        "VALUES (:number, :serialNumber, :compensationAmount, :playAmount, :id) "
        "ON CONFLICT(号码) DO UPDATE SET "
        "流水号 = excluded.流水号, "
        "赔付金额 = excluded.赔付金额, "
        "%1 = excluded.%1, "
        "ID = excluded.ID").arg(playColumn);

    QSqlQuery query(m_database);
    query.prepare(sql);
    query.bindValue(":number", record.number);
    query.bindValue(":serialNumber", record.serialNumber);
    query.bindValue(":compensationAmount", record.compensationAmount);
    query.bindValue(":playAmount", record.playAmount);
    query.bindValue(":id", record.id);

    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return false;
    }

    return true;
}

QList<NumberCompareRecord> NumberCompareRepository::topByCompensation(int limit) const
{
    QList<NumberCompareRecord> records;
    QSqlQuery query(m_database);
    query.prepare("SELECT 号码, 流水号, 赔付金额, ID FROM 号码比对 "
                  "ORDER BY 赔付金额 DESC LIMIT :limit");
    query.bindValue(":limit", limit);

    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return records;
    }

    while (query.next()) {
        NumberCompareRecord record;
        record.number = query.value(0).toString();
        record.serialNumber = query.value(1).toString();
        record.compensationAmount = query.value(2).toInt();
        record.id = query.value(3).toString();
        records.append(record);
    }

    return records;
}

QString NumberCompareRepository::lastError() const
{
    return m_lastError;
}
