// Placeholder Qt window. Milestone 1 replaces this with the channel rack and step sequencer.
#include <QApplication>
#include <QLabel>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("FreeStudio");
    QLabel label("FreeStudio: channel rack coming in milestone 1");
    label.resize(480, 120);
    label.setAlignment(Qt::AlignCenter);
    label.show();
    return QApplication::exec();
}
