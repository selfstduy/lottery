#include "print/ZintShim.h"

#include <QLibrary>
#include <QImage>
#include <QPainter>
#include <QRect>
#include <QVector>
#include <cstring>

namespace {

constexpr int kBarcodePdf417 = 55;
constexpr float kPdf417RowHeightFactor = 2.0f;
constexpr int kPdf417StartCols = 17;
constexpr int kPdf417StopSkipCols = 18;
constexpr int kPdf417StopBlockModules = 8;
constexpr int kPdf417StopGapModules = 2;
constexpr int kPdf417StopThinLines = 2;
constexpr int kPdf417StopDrawModules =
    kPdf417StopBlockModules + kPdf417StopGapModules + kPdf417StopThinLines
    + kPdf417StopGapModules * (kPdf417StopThinLines - 1);

void drawRightGuardBar(QPainter &painter, int x, int y, int rowHeight, int moduleWidth)
{
    const int guardBlockWidth = moduleWidth * kPdf417StopBlockModules;
    const int guardLineGap = moduleWidth * kPdf417StopGapModules;

    painter.fillRect(QRect(x, y, guardBlockWidth, rowHeight), Qt::black);
    int lineX = x + guardBlockWidth + guardLineGap;
    for (int i = 0; i < kPdf417StopThinLines; ++i) {
        painter.fillRect(QRect(lineX, y, moduleWidth, rowHeight), Qt::black);
        lineX += guardLineGap;
    }
}

QVector<int> buildColumnEdges(const QRect &rect, int symbolWidth, int symbolRows,
                              int &outRowHeight, int &outBaseModuleWidth)
{
    QVector<int> edges;
    if (symbolWidth <= 0 || symbolRows <= 0) {
        outRowHeight = 1;
        outBaseModuleWidth = 1;
        edges = QVector<int>(1, rect.x());
        return edges;
    }

    outRowHeight = qMax(1, qRound(rect.height() / static_cast<double>(symbolRows)));
    outBaseModuleWidth = qMax(1, qRound(outRowHeight / kPdf417RowHeightFactor));
    outRowHeight = qMax(1, qRound(outBaseModuleWidth * kPdf417RowHeightFactor));

    const int drawableCols = symbolWidth - kPdf417StopSkipCols;
    const int dataCols = drawableCols - kPdf417StartCols;
    edges.resize(drawableCols + 1);

    if (dataCols <= 0) {
        const int uniformWidth = qMax(1, rect.width() / drawableCols);
        int x = rect.x();
        for (int col = 0; col < drawableCols; ++col) {
            edges[col] = x;
            x += uniformWidth;
        }
        edges[drawableCols] = rect.x() + rect.width() - kPdf417StopDrawModules * outBaseModuleWidth;
        return edges;
    }

    const int dataLeft = rect.x() + kPdf417StartCols * outBaseModuleWidth;
    const int dataRight = rect.x() + rect.width() - kPdf417StopDrawModules * outBaseModuleWidth;
    const int dataWidth = qMax(0, dataRight - dataLeft);
    const int baseDataWidth = dataWidth / dataCols;
    const int dataRemainder = dataWidth % dataCols;

    int x = rect.x();
    for (int col = 0; col < kPdf417StartCols; ++col) {
        edges[col] = x;
        x += outBaseModuleWidth;
    }

    x = dataLeft;
    for (int i = 0; i < dataCols; ++i) {
        edges[kPdf417StartCols + i] = x;
        x += baseDataWidth + (i < dataRemainder ? 1 : 0);
    }
    edges[drawableCols] = dataRight;
    return edges;
}

#pragma pack(push, 8)
struct ZintStructApp {
    int index;
    int count;
    char id[32];
};

// 必须与 libzint64.dll (zint 2.13) 的 zint_symbol 布局完全一致。
struct ZintSymbol {
    int symbology;
    float height;
    float scale;
    int whitespace_width;
    int whitespace_height;
    int border_width;
    int output_options;
    char fgcolour[16];
    char bgcolour[16];
    char *fgcolor;
    char *bgcolor;
    char outfile[256];
    char primary[128];
    int option_1;
    int option_2;
    int option_3;
    int show_hrt;
    int input_mode;
    int eci;
    float dpmm;
    float dot_size;
    float text_gap;
    float guard_descent;
    ZintStructApp structapp;
    int warn_level;
    int debug;
    unsigned char text[200];
    int rows;
    int width;
    unsigned char encoded_data[200][144];
    float row_height[200];
    char errtxt[100];
    unsigned char *bitmap;
    int bitmap_width;
    int bitmap_height;
    unsigned char *alphamap;
    void *vector;
};
#pragma pack(pop)

using CreateFn = ZintSymbol *(*)();
using DeleteFn = void (*)(ZintSymbol *);
using ClearFn = void (*)(ZintSymbol *);
using EncodeFn = int (*)(ZintSymbol *, const unsigned char *, int);
using BufferFn = int (*)(ZintSymbol *, int);

QLibrary *loadedZintLibrary()
{
    static QLibrary lib64(QStringLiteral("libzint64"));
    if (lib64.load()) {
        return &lib64;
    }
    static QLibrary lib32(QStringLiteral("libzint"));
    if (lib32.load()) {
        return &lib32;
    }
    return nullptr;
}

CreateFn resolveCreate(QLibrary &lib)
{
    auto fn = reinterpret_cast<CreateFn>(lib.resolve("ZBarcode_Create"));
    if (!fn) {
        fn = reinterpret_cast<CreateFn>(lib.resolve("Barcode_Create"));
    }
    return fn;
}

DeleteFn resolveDelete(QLibrary &lib)
{
    auto fn = reinterpret_cast<DeleteFn>(lib.resolve("ZBarcode_Delete"));
    if (!fn) {
        fn = reinterpret_cast<DeleteFn>(lib.resolve("Barcode_Delete"));
    }
    return fn;
}

ClearFn resolveClear(QLibrary &lib)
{
    auto fn = reinterpret_cast<ClearFn>(lib.resolve("ZBarcode_Clear"));
    if (!fn) {
        fn = reinterpret_cast<ClearFn>(lib.resolve("Barcode_Clear"));
    }
    return fn;
}

EncodeFn resolveEncode(QLibrary &lib)
{
    auto fn = reinterpret_cast<EncodeFn>(lib.resolve("ZBarcode_Encode"));
    if (!fn) {
        fn = reinterpret_cast<EncodeFn>(lib.resolve("Barcode_Encode"));
    }
    return fn;
}

BufferFn resolveBuffer(QLibrary &lib)
{
    auto fn = reinterpret_cast<BufferFn>(lib.resolve("ZBarcode_Buffer"));
    if (!fn) {
        fn = reinterpret_cast<BufferFn>(lib.resolve("Barcode_Buffer"));
    }
    return fn;
}

bool usesLegacyAsciiModules(const ZintSymbol &symbol)
{
    if (symbol.rows <= 0 || symbol.width <= 0) {
        return false;
    }
    const unsigned char first = symbol.encoded_data[0][0];
    const unsigned char second = symbol.width > 1 ? symbol.encoded_data[0][1] : 0;
    return (first == '0' || first == '1') && (second == '0' || second == '1');
}

bool isModuleSet(const ZintSymbol &symbol, int row, int col)
{
    if (row < 0 || row >= symbol.rows || col < 0 || col >= symbol.width) {
        return false;
    }
    if (usesLegacyAsciiModules(symbol)) {
        const unsigned char value = symbol.encoded_data[row][col];
        return value == '1' || value == 1;
    }
    return (symbol.encoded_data[row][col >> 3] >> (col & 0x07)) & 1;
}

QRect barcodeBitmapRect(const QRect &bounds, int nativeWidth, int nativeHeight)
{
    if (nativeWidth <= 0 || nativeHeight <= 0) {
        return bounds;
    }

    const int drawW = bounds.width();
    const int drawH = qMax(1, qRound(drawW * static_cast<double>(nativeHeight) / nativeWidth));
    return QRect(bounds.x(), bounds.y(), drawW, drawH);
}

bool drawEncodedModules(QPainter &painter, const QRect &rect, const ZintSymbol &symbol)
{
    if (symbol.rows <= 0 || symbol.width <= 0) {
        return false;
    }

    int rowHeight = 1;
    int baseModuleWidth = 1;
    const QVector<int> columnEdges =
        buildColumnEdges(rect, symbol.width, symbol.rows, rowHeight, baseModuleWidth);
    const int drawableCols = symbol.width - kPdf417StopSkipCols;
    const int guardX = rect.x() + rect.width() - kPdf417StopDrawModules * baseModuleWidth;

    int y = rect.y();
    for (int row = 0; row < symbol.rows; ++row) {
        const int currentRowHeight = (row == symbol.rows - 1)
            ? rect.bottom() - y + 1
            : rowHeight;
        for (int col = 0; col < drawableCols; ++col) {
            if (!isModuleSet(symbol, row, col)) {
                continue;
            }
            const int x = columnEdges[col];
            const int w = columnEdges[col + 1] - x;
            if (w > 0) {
                painter.fillRect(QRect(x, y, w, currentRowHeight), Qt::black);
            }
        }
        drawRightGuardBar(painter, guardX, y, currentRowHeight, baseModuleWidth);
        y += currentRowHeight;
    }

    return true;
}

bool drawBitmapModules(QPainter &painter, const QRect &rect, const ZintSymbol &symbol)
{
    if (!symbol.bitmap || symbol.bitmap_width <= 0 || symbol.bitmap_height <= 0) {
        return false;
    }

    const int byteCount = symbol.bitmap_width * symbol.bitmap_height * 3;
    QImage image(symbol.bitmap_width, symbol.bitmap_height, QImage::Format_RGB32);
    image.fill(Qt::white);

    for (int y = 0; y < symbol.bitmap_height; ++y) {
        for (int x = 0; x < symbol.bitmap_width; ++x) {
            const int idx = (y * symbol.bitmap_width + x) * 3;
            if (idx + 2 >= byteCount) {
                break;
            }
            const int r = symbol.bitmap[idx];
            const int g = symbol.bitmap[idx + 1];
            const int b = symbol.bitmap[idx + 2];
            if (r < 160 && g < 160 && b < 160) {
                image.setPixel(x, y, qRgb(0, 0, 0));
            }
        }
    }

    painter.drawImage(barcodeBitmapRect(rect, image.width(), image.height()), image);
    return true;
}

void configureSymbol(ZintSymbol *symbol)
{
    symbol->symbology = kBarcodePdf417;
    symbol->show_hrt = 0;
    symbol->scale = 2.0f;
    symbol->height = 2.0f;
    symbol->dot_size = 0.8f;
    symbol->text_gap = 1.0f;
    symbol->guard_descent = 5.0f;
    symbol->option_1 = -1;
    symbol->option_2 = 0;
    symbol->option_3 = 0;
}

} // namespace

namespace ZintShim {

bool drawPdf417(QPainter &painter, const QRect &rect, const QString &text, int *outRows)
{
    QLibrary *library = loadedZintLibrary();
    if (!library) {
        return false;
    }

    const CreateFn create = resolveCreate(*library);
    const DeleteFn deleteFn = resolveDelete(*library);
    const ClearFn clearFn = resolveClear(*library);
    const EncodeFn encode = resolveEncode(*library);
    const BufferFn buffer = resolveBuffer(*library);
    if (!create || !deleteFn || !encode) {
        return false;
    }

    ZintSymbol *symbol = create();
    if (!symbol) {
        return false;
    }
    if (clearFn) {
        clearFn(symbol);
    } else {
        std::memset(symbol, 0, sizeof(ZintSymbol));
    }
    configureSymbol(symbol);

    const QByteArray payload = text.toUtf8();
    const int rc = encode(symbol, reinterpret_cast<const unsigned char *>(payload.constData()),
                          payload.isEmpty() ? 0 : payload.size());
    // rc=4 仅为 ZINT_WARN_NONCOMPLIANT，编码数据仍可用。
    if (rc >= 5) {
        deleteFn(symbol);
        return false;
    }

    if (outRows) {
        *outRows = symbol->rows;
    }

    painter.save();
    painter.fillRect(rect, Qt::white);
    bool drawn = drawEncodedModules(painter, rect, *symbol);
    if (!drawn && buffer && buffer(symbol, 0) == 0) {
        drawn = drawBitmapModules(painter, rect, *symbol);
    }
    painter.restore();

    deleteFn(symbol);
    return drawn;
}

} // namespace ZintShim
