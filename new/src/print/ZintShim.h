#pragma once

#include <QRect>
#include <QString>

class QPainter;

namespace ZintShim {

// 原版 AA.exe 通过 libzint.dll(32位) 生成 PDF417 验票码条码。
// Qt 64位客户端优先加载同目录 libzint64.dll; 也可放 32位 libzint.dll(仅32位程序可用)。
// 缺失时由 PrintService 回退到手绘条码。
bool drawPdf417(QPainter &painter, const QRect &rect, const QString &text, int *outRows = nullptr);

} // namespace ZintShim
