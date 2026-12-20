#pragma once

#include <QList>
#include <QSqlDatabase>
#include <QString>

struct NumberCompareRecord
{
    QString number;
    QString serialNumber;
    int compensationAmount = 0;
    QString playType;
    int playAmount = 0;
    QString id;
};

class NumberCompareRepository
{
public:
    explicit NumberCompareRepository(QSqlDatabase database);

    bool clear();
    bool upsert(const NumberCompareRecord &record);
    QList<NumberCompareRecord> topByCompensation(int limit = 200) const;
    QString lastError() const;

private:
    QSqlDatabase m_database;
    mutable QString m_lastError;
};
