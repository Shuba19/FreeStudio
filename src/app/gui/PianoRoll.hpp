#pragma once

#include "Studio.hpp"
#include "TimeCanvas.hpp"

#include <QPushButton>

#include <set>

namespace freestudio::app {

class Panel;

/// Notes of the selected channel in the current pattern, with ghost notes of the other
/// melodic channels, slides for the 808 and synths, and a velocity lane.
class PianoRoll final : public TimeCanvas {
    Q_OBJECT
public:
    explicit PianoRoll(Studio& studio, QWidget* parent = nullptr);
    /// Adds the scale, snap, slide and ghost chips to the panel around it.
    void addChips(Panel& panel);

protected:
    void paint(QPainter& p) override;
    void zoom(double factor, double x) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void leaveEvent(QEvent* e) override;

private:
    enum class Drag { None, Move, Resize, Erase, Select, Velocity, Keys };

    [[nodiscard]] double rowHeight() const { return 14.0; }
    [[nodiscard]] double tickWidth() const { return stepWidth_ / static_cast<double>(core::kStepTicks); }
    [[nodiscard]] double xOf(double tick) const;
    [[nodiscard]] double yOf(int key) const;
    [[nodiscard]] double tickAt(double x) const;
    [[nodiscard]] int keyAt(double y) const;
    [[nodiscard]] QRectF gridRect() const;
    [[nodiscard]] QRectF velocityRect() const;
    [[nodiscard]] core::Ticks snapped(double tick, bool floor) const;
    [[nodiscard]] bool inScale(int key) const;
    [[nodiscard]] const std::vector<core::Note>& notes() const;
    [[nodiscard]] int noteAt(const QPointF& pos, bool* edge) const;
    void editNotes(const QString& label, const std::function<void(std::vector<core::Note>&)>& change, const QString& merge = {});

    void gridPress(const QMouseEvent& e);
    void gridMove(const QMouseEvent& e);
    void gridRelease(const QMouseEvent& e);
    void setVelocity(const QPointF& pos);
    void audition(int key);
    void focusNotes();
    void refresh();

    Studio& s_;
    double stepWidth_ = 22.0;
    core::Ticks snap_ = core::kStepTicks;
    core::Ticks lastLength_ = 2 * core::kStepTicks;
    int root_ = 5;       // F
    int scale_ = 2;      // index into the scale table; 0 = off
    bool slide_ = false, ghosts_ = true;
    std::set<int> selected_;

    Drag drag_ = Drag::None;
    QPointF from_;
    std::vector<core::Note> before_;   // notes as they were when the drag began
    int grabbed_ = -1;
    int sounding_ = -1, soundingChannel_ = 0;
    QRectF band_;
    QString merge_;
    int gesture_ = 0;
    double lastX_ = -1;
    std::string shown_;
};

} // namespace freestudio::app
