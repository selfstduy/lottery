#include <QApplication>
#include <QFont>
#include <QMessageBox>
#include <QPalette>
#include <QColor>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QDir>

#include "db/DatabaseManager.h"
#include "ui/MainWindow.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("ASA Clean Client");
    QApplication::setOrganizationName("CleanRewrite");
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    QApplication::setFont(QFont("Microsoft YaHei", 9));

    QPalette palette;
    palette.setColor(QPalette::Window, QColor(240, 240, 240));
    palette.setColor(QPalette::WindowText, Qt::black);
    palette.setColor(QPalette::Base, Qt::white);
    palette.setColor(QPalette::AlternateBase, QColor(248, 248, 248));
    palette.setColor(QPalette::Text, Qt::black);
    palette.setColor(QPalette::Button, QColor(240, 240, 240));
    palette.setColor(QPalette::ButtonText, Qt::black);
    palette.setColor(QPalette::Highlight, QColor(0x16, 0x88, 0xc7));
    palette.setColor(QPalette::HighlightedText, Qt::white);
    QApplication::setPalette(palette);

    const QString appDataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(appDataPath);

    DatabaseManager database;
    if (!database.open(appDataPath + "/data.db")) {
        QMessageBox::critical(nullptr, "数据库错误", database.lastError());
        return 1;
    }

    MainWindow window(database);
    window.resize(1180, 760);
    window.show();

    return QApplication::exec();
}
