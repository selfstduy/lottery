#pragma once

#include "TicketData.h"

#include <QObject>

class QPrinter;
class QWidget;

class PrintService : public QObject
{
    Q_OBJECT

public:
    explicit PrintService(QObject *parent = nullptr);

    bool printPreview(const TicketPrintData &data, QWidget *parent = nullptr);
    bool print(const TicketPrintData &data, QWidget *parent = nullptr);
    QString lastError() const;

private:
    void renderTicket(QPrinter *printer, const TicketPrintData &data);

    QString m_lastError;
};
