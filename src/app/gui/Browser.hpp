#pragma once

#include "Panel.hpp"
#include "Studio.hpp"
#include "Surface.hpp"

#include <QLineEdit>
#include <QTreeWidget>

namespace freestudio::app {

/// Tree with our drag formats: sounds and plugins can be dropped on the rack and playlist.
class BrowserTree final : public QTreeWidget {
    Q_OBJECT
public:
    using QTreeWidget::QTreeWidget;

protected:
    [[nodiscard]] QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override;
};

/// Waveform and buttons for the selected sound.
class PreviewStrip final : public Surface {
    Q_OBJECT
public:
    explicit PreviewStrip(Studio& studio, QWidget* parent = nullptr);
    void show(const QString& source);

protected:
    void paint(QPainter& p) override;

private:
    Studio& s_;
    QString source_;
    std::shared_ptr<const studio::Sample> sample_;
};

/// Sounds, plugins and rig presets.
class Browser final : public QWidget {
    Q_OBJECT
public:
    explicit Browser(Studio& studio, QWidget* parent = nullptr);

private:
    enum class Tab { Sounds, Plugins, Presets };
    void fill();
    void fillSounds();
    void fillPlugins();
    void fillPresets();
    void expandFolder(QTreeWidgetItem* item);
    void activate(QTreeWidgetItem* item);
    void menu(const QPoint& pos);
    void addFolder();

    Studio& s_;
    Panel* panel_;
    QLineEdit* search_;
    BrowserTree* tree_;
    PreviewStrip* preview_;
    QPushButton* action_;
    Tab tab_ = Tab::Sounds;
};

} // namespace freestudio::app
