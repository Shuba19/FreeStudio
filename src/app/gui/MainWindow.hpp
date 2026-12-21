#pragma once

#include "Studio.hpp"

#include <QMainWindow>
#include <QMap>
#include <QSplitter>

class QMenu;
class QMenuBar;
class QPushButton;

namespace freestudio::app {

/// Lays the panels out, owns the menus and shortcuts, and plays notes from the computer keyboard.
class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(Studio& studio);

    enum class Space { Make, Studio, Mix, Perform };
    void setWorkspace(Space space);
    /// Opens a project folder, asking about unsaved changes first.
    void openPath(const QString& folder);

protected:
    void closeEvent(QCloseEvent* e) override;
    bool eventFilter(QObject* watched, QEvent* e) override;

private:
    void buildPanels();
    void buildMenus(QMenuBar& bar);
    [[nodiscard]] bool mayDiscard();
    bool save(bool askWhere);
    void exportAudio(bool song);
    void addChannelMenu(QPoint at);
    void showShortcuts();
    void updateTitle();
    void releaseKeys();

    Studio& s_;
    QWidget *browser_ = nullptr, *rack_ = nullptr, *piano_ = nullptr, *playlist_ = nullptr, *mixer_ = nullptr, *rig_ = nullptr,
            *pads_ = nullptr, *deck_ = nullptr;
    QSplitter *columns_ = nullptr, *centre_ = nullptr, *top_ = nullptr, *bottom_ = nullptr, *right_ = nullptr;
    QList<QPushButton*> spaceButtons_;
    Space space_ = Space::Make;
    struct Held {
        int channel, key;
    };
    QMap<int, Held> held_;   ///< Typing-keyboard notes that are down, by Qt key.
    int octave_ = 0;
};

} // namespace freestudio::app
