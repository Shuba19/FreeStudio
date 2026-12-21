#pragma once

#include "Studio.hpp"
#include "TimeCanvas.hpp"

#include <set>

namespace freestudio::app {

class Panel;

/// The arrangement: pattern blocks and audio clips on free tracks.
class Playlist final : public TimeCanvas {
    Q_OBJECT
public:
    explicit Playlist(Studio& studio, QWidget* parent = nullptr);
    void addChips(Panel& panel);

protected:
    void paint(QPainter& p) override;
    void zoom(double factor, double x) override;
    void keyPressEvent(QKeyEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    enum class Tool { Paint, Slice, Select };
    enum class Drag { None, Move, Resize, Erase, Select, Paint };

    [[nodiscard]] double tickWidth() const { return barWidth_ / static_cast<double>(core::kBarTicks); }
    [[nodiscard]] double xOf(double tick) const;
    [[nodiscard]] double yOf(int track) const;
    [[nodiscard]] double tickAt(double x) const;
    [[nodiscard]] int trackAt(double y) const;
    [[nodiscard]] core::Ticks snapped(double tick, bool floor) const;
    [[nodiscard]] QRectF clipRect(const core::Clip& c) const;
    [[nodiscard]] int clipAt(const QPointF& pos, bool* edge) const;
    [[nodiscard]] QRectF laneRect() const;
    void drawClip(QPainter& p, const core::Clip& c, bool selected);
    void placePattern(const QPointF& pos);
    void slice(const QPointF& pos);
    void press(const QMouseEvent& e);
    void move(const QMouseEvent& e);
    void clipMenu(int index, QPoint at);
    void trackMenu(int track, QPoint at);

    Studio& s_;
    Tool tool_ = Tool::Paint;
    double barWidth_ = 72.0;
    core::Ticks snap_ = core::kBarTicks;
    std::set<int> selected_;
    Drag drag_ = Drag::None;
    QPointF from_;
    std::vector<core::Clip> before_;
    int grabbed_ = -1;
    QRectF band_;
    QString merge_;
    int gesture_ = 0;
    double lastX_ = -1;
    core::Ticks loopFrom_ = 0;
};

} // namespace freestudio::app
