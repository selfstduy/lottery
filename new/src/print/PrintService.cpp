#include "print/PrintService.h"
#include "print/ZintShim.h"

#include <QDialog>
#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <QPrinterInfo>

namespace {

QString trimmedSection(const QString &text, int index)
{
    return text.section('-', index, index).trimmed();
}

QString saleDateText(const QString &saleTime)
{
    const QString value = saleTime.trimmed();
    const int dash = value.indexOf('-');
    if (dash > 0) {
        return value.left(dash);
    }
    const int space = value.indexOf(' ');
    return space > 0 ? value.left(space) : value;
}

QString normalizedTicketCode(const QString &text)
{
    return text.trimmed();
}

QString welfareContributionText(const QString &amountText)
{
    QString normalized = amountText.trimmed();
    normalized.remove("元");
    bool ok = false;
    const double amount = normalized.toDouble(&ok);
    const double contribution = ok ? amount * 0.34 : 0.0;
    return QString::number(contribution, 'f', 2);
}

QString drawNumberText(const QString &raw, const QString &issue)
{
    const QString value = raw.trimmed();
    if (value.contains("期开奖号")) {
        return value;
    }
    return "第" + issue + "期开奖号：" + value;
}

std::pair<QString, QString> splitNumberLine(const QString &raw)
{
    QString value = raw.trimmed();
    if (value.isEmpty()) {
        return {QString(), QString()};
    }

    QString multiplier = "1";
    const int quantityIndex = value.indexOf("数量");
    const int timesIndex = value.indexOf("倍");
    if (quantityIndex >= 0) {
        multiplier = value.mid(quantityIndex + 2).trimmed();
        value = value.left(quantityIndex).trimmed();
    } else if (timesIndex >= 0) {
        multiplier = value.mid(timesIndex + 1).trimmed();
        value = value.left(timesIndex).trimmed();
    }
    if (multiplier.isEmpty()) {
        multiplier = "1";
    }
    return {value, multiplier};
}

void drawGuardBar(QPainter &painter, int x, int y, int rowHeight, int moduleWidth)
{
    const int guardBlockWidth = moduleWidth * 8;
    const int guardLineGap = moduleWidth * 2;
    const int guardThinLineCount = 3;

    painter.fillRect(QRect(x, y, guardBlockWidth, rowHeight), Qt::black);
    int lineX = x + guardBlockWidth + guardLineGap;
    for (int i = 0; i < guardThinLineCount; ++i) {
        painter.fillRect(QRect(lineX, y, moduleWidth, rowHeight), Qt::black);
        lineX += guardLineGap;
    }
}

void drawLegacyStackedBarcode(QPainter &painter, const QRect &rect, const QString &text)
{
    painter.save();
    painter.fillRect(rect, Qt::white);

    quint32 state = 2166136261u;
    const QByteArray bytes = text.toLatin1();
    for (char byte : bytes) {
        state ^= static_cast<unsigned char>(byte);
        state *= 16777619u;
    }

    constexpr int kRowCount = 6;
    const int moduleWidth = qMax(5, rect.width() / 140);
    const int rowHeight = qMax(10, (rect.height() - 8) / kRowCount);
    const int top = rect.top() + 4;
    const int margin = qMax(4, moduleWidth);
    const int guardWidth = moduleWidth * 8 + moduleWidth * 2 + 3 * moduleWidth * 2;
    const int startX = rect.left() + margin;
    const int stopX = rect.right() - margin - guardWidth;

    for (int row = 0; row < kRowCount; ++row) {
        const int rowTop = top + row * rowHeight;
        drawGuardBar(painter, startX, rowTop, rowHeight, moduleWidth);

        int x = startX + guardWidth + moduleWidth;
        const int contentRight = stopX - moduleWidth;
        quint32 rowState = state + static_cast<quint32>(row * 2654435761u);
        while (x < contentRight) {
            rowState = rowState * 1103515245u + 12345u + static_cast<quint32>(row * 97);
            const int blackModules = 1 + static_cast<int>((rowState >> 28) & 0x03);
            const int whiteModules = 1 + static_cast<int>((rowState >> 25) & 0x03);
            const int width = qMin(blackModules * moduleWidth, contentRight - x);
            painter.fillRect(QRect(x, rowTop, width, rowHeight), Qt::black);
            x += width + whiteModules * moduleWidth;
        }

        drawGuardBar(painter, stopX, rowTop, rowHeight, moduleWidth);
    }

    painter.restore();
}

void drawTicketBarcode(QPainter &painter, const QRect &rect, const QString &text)
{
    if (ZintShim::drawPdf417(painter, rect, text)) {
        return;
    }

    drawLegacyStackedBarcode(painter, rect, text);
}

// 顶部串码：15pt 固定，AbsoluteSpacing -1，串码中心落在画布中部略偏右（约 51%）。
void drawTopSaleCode(QPainter &painter, const QRect &band, const QString &code, int basePointSize)
{
    if (code.isEmpty() || band.width() <= 0) {
        return;
    }

    QFont font("Consolas", basePointSize, QFont::Bold);
    font.setLetterSpacing(QFont::AbsoluteSpacing, -1);

    painter.setFont(font);
    const QFontMetrics metrics(font);
    const int textWidth = metrics.horizontalAdvance(code);
    const int anchorCenterX = band.x() + qRound(band.width() * 0.30);
    const int x = anchorCenterX - textWidth / 2;
    const int baselineY = band.y() + (band.height() + metrics.ascent() - metrics.descent()) / 2;
    painter.drawText(x, baselineY, code);
}

} // namespace

PrintService::PrintService(QObject *parent)
    : QObject(parent)
{
}

bool PrintService::printPreview(const TicketPrintData &data, QWidget *parent)
{
    QPrinter printer(QPrinter::HighResolution);
    if (!data.printerName.trimmed().isEmpty()) {
        printer.setPrinterName(data.printerName.trimmed());
    }
    QPrintPreviewDialog preview(&printer, parent);
    preview.setWindowTitle("票据打印预览");

    connect(&preview, &QPrintPreviewDialog::paintRequested, this, [this, data](QPrinter *previewPrinter) {
        renderTicket(previewPrinter, data);
    });

    preview.exec();
    return true;
}

bool PrintService::print(const TicketPrintData &data, QWidget *parent)
{
    Q_UNUSED(parent);
    m_lastError.clear();

    const QString printerName = data.printerName.trimmed();
    if (printerName.isEmpty()) {
        m_lastError = "未选择打印机";
        return false;
    }

    // 大小写不敏感匹配，找到系统中实际的打印机名称
    QString resolvedName = printerName;
    const QList<QPrinterInfo> available = QPrinterInfo::availablePrinters();
    bool found = false;
    for (const QPrinterInfo &info : available) {
        if (info.printerName().compare(printerName, Qt::CaseInsensitive) == 0) {
            resolvedName = info.printerName();
            found = true;
            break;
        }
    }
    if (!found) {
        m_lastError = "未找到打印机：" + printerName;
        return false;
    }

    QPrinter printer(QPrinter::HighResolution);
    printer.setPrinterName(resolvedName);
    if (!printer.isValid()) {
        m_lastError = "打印机不可用：" + resolvedName;
        return false;
    }

    renderTicket(&printer, data);
    return m_lastError.isEmpty();
}

QString PrintService::lastError() const
{
    return m_lastError;
}

void PrintService::renderTicket(QPrinter *printer, const TicketPrintData &data)
{
    m_lastError.clear();
    QPainter painter(printer);
    if (!painter.isActive()) {
        m_lastError = "无法初始化打印绘制器";
        return;
    }

    const QRectF page = printer->pageRect(QPrinter::DevicePixel);
    const int canvasWidth = qMax(360, data.width);
    const int left = 40 + data.rightOffset;

    // 整体下移量（毫米）。基于打印机物理 DPI 换算成设备像素，
    // 直接加到 painter.translate 的 top 上，确保票面所有内容（含条码）一并下移。
    constexpr double kGlobalTopShiftMm = 23.0;
    constexpr double kTicketDownShiftMm = 0.0;
    const int globalTopShiftPx = qRound(printer->logicalDpiY() * kGlobalTopShiftMm / 25.4);
    const int ticketDownShiftPx = qRound(printer->logicalDpiY() * kTicketDownShiftMm / 25.4);
    const int top = 90 + data.topOffset + globalTopShiftPx + ticketDownShiftPx;

    const int targetWidth = qMax(240, qMin(canvasWidth, static_cast<int>(page.width()) - qMax(0, left) - 24));
    const double scale = static_cast<double>(targetWidth) / static_cast<double>(canvasWidth);
    const int ticketVerticalShift = qRound(canvasWidth * 38.0 / 80.0);

    painter.save();
    painter.translate(left, top);
    painter.scale(scale, scale);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setPen(Qt::black);

    QFont headerFont("SimHei", 18, QFont::DemiBold);
    QFont bodyFont("SimHei", 13, QFont::DemiBold);
    QFont timeFont("SimHei", 11, QFont::DemiBold);
    QFont numberFont("SimHei", 17, QFont::DemiBold);
    QFont footerLabelFont("SimHei", 13, QFont::DemiBold);
    QFont footerCodeFont("Consolas", 12, QFont::Bold);

    // 顶部串码：15pt，中部偏右定位，不强制与票头左右边对齐。
    const int saleCodeLineHeight = qRound(canvasWidth * 32.0 / 803.0);
    const int saleCodeFontPt = qMax(13, qRound(canvasWidth * 15.0 / 803.0));

    const QString issue = trimmedSection(data.saleIssue, 0);
    const QString serial = data.flowSerial.trimmed().isEmpty()
        ? trimmedSection(data.saleIssue, 1)
        : data.flowSerial.trimmed();
    const QString amount = data.multiplier.trimmed().isEmpty() ? "0.00" : data.multiplier.trimmed();
    const QString code = normalizedTicketCode(data.saleNumber);
    const QString drawDate = saleDateText(data.saleTime);
    const int topContentShift = qRound(canvasWidth * 2.0 / 80.0);
    // 顶部区块（串码→号码行）向公益语靠拢的额外下移量
    const int topContentDownShift = 35;
    constexpr int kUniformDownShift = 25;
    constexpr int kTextDownShift = 45;

    int y = 110 + kUniformDownShift + topContentShift + ticketVerticalShift + topContentDownShift;
    const QRect saleCodeBand(0, y + 14 + kTextDownShift, canvasWidth, saleCodeLineHeight);
    drawTopSaleCode(painter, saleCodeBand, code, saleCodeFontPt);
    y = 170 + kUniformDownShift + topContentShift + ticketVerticalShift + topContentDownShift;

    painter.setFont(headerFont);
    painter.drawText(QRect(0, y - 3 + kTextDownShift, canvasWidth, 44), Qt::AlignHCenter | Qt::AlignVCenter,
                     data.playType.contains("快乐8") ? "快乐8" : "3D");
    y = 240 + kUniformDownShift + topContentShift + ticketVerticalShift + topContentDownShift;

    painter.setFont(bodyFont);
    painter.drawText(QPoint(0, y + 28 + kTextDownShift), "期号:" + issue);
    painter.drawText(QPoint(270, y + 28 + kTextDownShift), "流水号:" + serial);
    painter.drawText(QPoint(540, y + 28 + kTextDownShift), "多期:1");
    y += 46;

    painter.drawText(QPoint(0, y + 28 + kTextDownShift), "金额:" + amount + "元");
    painter.drawText(QPoint(270, y + 28 + kTextDownShift), "玩法:" + data.playType);
    y += 46;

    painter.setFont(timeFont);
    painter.drawText(QPoint(0, y + 27 + kTextDownShift), "销售时间:" + data.saleTime);
    painter.drawText(QPoint(550, y + 27 + kTextDownShift), "开奖:" + drawDate);
    y = 376 + kUniformDownShift + topContentShift + ticketVerticalShift + topContentDownShift;

    constexpr int kNumberValueStartX = 70;
    for (const QString &number : data.numbers) {
        const auto [value, multiplier] = splitNumberLine(number);
        if (value.isEmpty()) {
            continue;
        }

        painter.setFont(numberFont);
        painter.drawText(QRect(0, y - 4 + kTextDownShift, canvasWidth, 52), Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("①"));

        painter.drawText(QRect(kNumberValueStartX, y - 4 + kTextDownShift, canvasWidth - kNumberValueStartX, 52),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         value + QStringLiteral("    [") + multiplier + QStringLiteral("倍]"));

        y += 46;
    }

    const int aboveBarcodeShift = qRound(canvasWidth * 28.0 / 803.0);
    const int footerTopGap = qRound(canvasWidth * 8.0 / 803.0);
    const int footerLineHeight = qRound(canvasWidth * 36.0 / 803.0);
    const int footerLineGap = qRound(canvasWidth * 14.0 / 803.0);
    const int barcodeTopGap = qRound(canvasWidth * 6.0 / 803.0);
    constexpr int kBarcodeDownShift = 45;

    const int barcodeAreaHeight = qRound(canvasWidth * 155.0 / 803.0);

    // 公益语 Y：kUniformDownShift 统一参与，topContentDownShift 抵消使其保持相对靠近位置
    y = qMax(y - topContentDownShift + 10, 454 + kUniformDownShift + ticketVerticalShift + aboveBarcodeShift);
    painter.setFont(bodyFont);
    painter.drawText(QRect(-20, y - 8 + kTextDownShift, canvasWidth + 40, 48), Qt::AlignHCenter | Qt::AlignVCenter,
                     "**感谢您为公益事业贡献" + welfareContributionText(amount) + "元**");
    y += 40 + footerTopGap;

    const QString address = data.address.trimmed();
    if (!address.isEmpty()) {
        painter.setFont(footerLabelFont);
        painter.drawText(QRect(0, y + kTextDownShift, canvasWidth, footerLineHeight),
                         Qt::AlignLeft | Qt::AlignVCenter, address);
        y += footerLineHeight + footerLineGap;
    }

    QString verificationDisplay = data.verificationCode;
    verificationDisplay.replace(QLatin1Char('-'), QChar(0x2014));

    const QString verificationLabel = QStringLiteral("验票码:");
    painter.setFont(footerLabelFont);
    const int verificationLabelWidth = painter.fontMetrics().horizontalAdvance(verificationLabel);
    painter.drawText(QRect(0, y + kTextDownShift, canvasWidth, footerLineHeight),
                     Qt::AlignLeft | Qt::AlignVCenter, verificationLabel);

    footerCodeFont.setLetterSpacing(QFont::PercentageSpacing, 100);
    painter.setFont(footerCodeFont);
    const int verificationCodeWidth = painter.fontMetrics().horizontalAdvance(verificationDisplay);
    const int barcodeWidth = verificationLabelWidth + 6 + verificationCodeWidth;
    painter.drawText(QRect(verificationLabelWidth + 6, y + kTextDownShift, canvasWidth - verificationLabelWidth - 6, footerLineHeight),
                     Qt::AlignLeft | Qt::AlignVCenter, verificationDisplay);
    y += footerLineHeight + footerLineGap;

    painter.setFont(footerLabelFont);
    painter.drawText(QRect(0, y + kTextDownShift, canvasWidth, footerLineHeight),
                     Qt::AlignLeft | Qt::AlignVCenter,
                     drawNumberText(data.drawNumber, issue));
    y += footerLineHeight + barcodeTopGap;

    drawTicketBarcode(painter, QRect(0, y + kBarcodeDownShift, barcodeWidth, barcodeAreaHeight), data.verificationCode);

    painter.restore();
}
