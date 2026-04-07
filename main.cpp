#include <QApplication>
#include <QIcon>

#include "mainwindow.h"

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    const QIcon appIcon(":/icons/ICON/ssh_pid_icon.ico");
    app.setWindowIcon(appIcon);
    MainWindow window;
    window.setWindowIcon(appIcon);
    window.show();
    return QApplication::exec();
}
