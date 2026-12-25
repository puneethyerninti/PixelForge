#include "ui/MainWindow.hpp"
#include "ui/Theme.hpp"

#include <QApplication>
#include <QIcon>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("PixelForge"));
    app.setApplicationDisplayName(QStringLiteral("PixelForge Pro"));
    app.setApplicationVersion(QStringLiteral("1.2.0"));
    app.setOrganizationName(QStringLiteral("PixelForge Studio"));
    app.setWindowIcon(QIcon(QStringLiteral(":/assets/pixelforge.png")));

    pixelforge::ui::applyModernDarkTheme(app);

    pixelforge::ui::MainWindow window;
    window.show();

    return app.exec();
}
