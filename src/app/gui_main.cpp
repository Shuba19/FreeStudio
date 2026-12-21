// The FreeStudio window. Everything it shows lives in gui/.
#include "MainWindow.hpp"
#include "Theme.hpp"

#include <QApplication>
#include <QCommandLineParser>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName("freestudio");
    QApplication::setApplicationName("FreeStudio");
    QApplication::setStyle("Fusion");

    QCommandLineParser args;
    args.setApplicationDescription("FreeStudio, a beat-making studio for Linux");
    args.addHelpOption();
    args.addPositionalArgument("project", "Project folder (.fsproj) to open", "[project]");
    args.process(app);

    (void)freestudio::app::ThemeManager::instance();   // styles the app before the first window
    freestudio::app::Studio studio;
    freestudio::app::MainWindow window(studio);
    if (!args.positionalArguments().isEmpty())
        window.openPath(args.positionalArguments().first());
    window.show();
    return QApplication::exec();
}
