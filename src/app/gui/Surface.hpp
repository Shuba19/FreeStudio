#pragma once

#include "Theme.hpp"

#include <QColor>
#include <QPainter>
#include <QPixmap>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QWidget>

#include <functional>
#include <vector>

namespace freestudio::app {

/// A value a knob, fader or number field edits.
struct Param {
    QString name;
    double value = 0.0, min = 0.0, max = 1.0, fallback = 0.0;
    std::function<void(double)> set;
    std::function<QString(double)> text;
    QString target;            ///< MIDI-learn target such as "mixer/3/volume"; empty = not learnable.
    double step = 0.0;         ///< Wheel step; 0 = 1/50 of the range.
    double dragPixels = 160;   ///< Mouse travel for the full range.
    bool typeOnDoubleClick = false;   ///< Otherwise a double click resets.
    std::function<void()> automate = {};   ///< Adds "Automate in the timeline" to the menu.
};

enum class ButtonLook { Plain, Chip, Bare };
enum class Icon { None, Play, Stop, Record, Rewind, Loop, Metronome, Plus, Pause };

void drawIcon(QPainter& p, const QRectF& r, Icon icon, const QColor& color);
void drawKnob(QPainter& p, const QRectF& r, double normalised, const QColor& color, bool bipolar = false,
              const QColor& face = {}, const QColor& track = {});
void drawShadowedNote(QPainter& p, const QRectF& r, const QColor& c, bool selected);

/// Base of the painted panels. While painting, a panel registers the controls it draws; mouse,
/// wheel, tooltip and context-menu handling for them lives here once.
class Surface : public QWidget {
    Q_OBJECT
public:
    explicit Surface(QWidget* parent = nullptr);

    /// Repaints everything. Hides QWidget::update() so the cached picture is dropped too.
    void update()
    {
        stale_ = true;
        QWidget::update();
    }

protected:
    struct Zone {
        QRectF rect;
        QString tip;
        Qt::CursorShape cursor = Qt::ArrowCursor;
        std::function<void(const QMouseEvent&)> press, move, release, doubleClick;
        std::function<void(QPoint global)> menu;
        std::function<void(int steps)> wheel;
    };

    /// Draws everything and registers the zones. Called from paintEvent().
    virtual void paint(QPainter& p) = 0;
    /// Moving parts on top, such as meters. With setCached(true), updateOverlay() redraws only
    /// these over a stored picture of what paint() drew.
    virtual void paintOverlay(QPainter&) {}
    void setCached(bool on) { cached_ = on; }
    void updateOverlay() { QWidget::update(); }
    /// Mouse events outside every zone.
    virtual void backgroundPress(QMouseEvent&) {}
    virtual void backgroundMove(QMouseEvent&) {}
    virtual void backgroundRelease(QMouseEvent&) {}
    virtual void backgroundDoubleClick(QMouseEvent&) {}

    Zone& zone(const QRectF& r, const QString& tip = {});
    void param(const QRectF& r, const Param& p, bool vertical = true);   ///< Behaviour only.
    void knob(QPainter& p, const QRectF& r, const Param& v, const QColor& color, bool bipolar = false);
    void button(QPainter& p, const QRectF& r, const QString& label, bool on, std::function<void()> click,
                const QString& tip = {}, ButtonLook look = ButtonLook::Plain, Icon icon = Icon::None,
                const QColor& onColor = {});

    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void leaveEvent(QEvent*) override;
    bool event(QEvent*) override;
    [[nodiscard]] QPointF mouse() const { return mouse_; }

private:
    Zone* hit(const QPointF& pos);
    std::vector<Zone> zones_;
    Zone active_;         // a copy: repainting during a drag rebuilds zones_
    bool dragging_ = false;
    bool cached_ = false, stale_ = true;
    QPixmap cache_;
    int wheelRest_ = 0;
    QPointF mouse_{-1, -1};
};

/// Set by the main window: asks which MIDI control should drive a target.
extern std::function<void(const QString& target, const QString& name)> g_midiLearn;

} // namespace freestudio::app
