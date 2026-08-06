#include <QApplication>
#include <clocale>
#include "MainWindow.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName("kinoplayer");

    // QApplication дёргает setlocale(LC_ALL, "") из окружения, что ломает
    // парсинг чисел внутри libmpv (ему обязательно нужен "C" для LC_NUMERIC).
    std::setlocale(LC_NUMERIC, "C");

    MainWindow window;
    window.show();

    return app.exec();
}
