#pragma once

#include <QString>
#include <QStringList>

struct TicketPrintData
{
    QString title = "票据打印";
    QString printerName;
    QString saleIssue;
    QString flowSerial;
    QString saleNumber;
    QString saleTime;
    QString drawNumber;
    QString verificationCode;
    QString address;
    QString playType;
    QString multiplier;
    QString activity;
    QStringList numbers;
    int width       = 803;
    int rightOffset = 0;
    int topOffset   = 0;
};
