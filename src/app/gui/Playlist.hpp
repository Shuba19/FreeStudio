#pragma once

#include "Studio.hpp"
#include "TimeCanvas.hpp"

#include <set>
#include <vector>

class QMenu;

namespace freestudio::app {

class Panel;

/// The timeline. MIDI tracks hold note clips for one instrument, audio tracks hold audio clips,
/// pattern tracks hold channel rack patterns. Automation lanes lie under the track they belong to;
/// lanes of strips without a track (master, buses, drum strips) come last.
class Playlist final : public TimeCanvas {
    Q_OBJECT
public:
    explicit Playlist(Studio& studio, QWidget* parent = nullptr);
    void addChips(Panel& panel);

Q_SIGNALS:
    void openPianoRoll();

protected:
    void paint(QPainter& p) override;
    void zoom(double factor, double x) override;
    void keyPressEvent(QKeyEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    enum class Tool { Paint, Slice, Select };
    enum class Drag { None, Move, Resize, TrimLeft, FadeIn, FadeOut, Erase, Select, Paint, Menu };
    enum class Edge { None, Left, Right };
    struct Row {
        int track = -1;    ///< Set on track rows, and on lanes that belong to a track.
        int insert = -1;   ///< Lanes only.
        int lane = -1;     ///< Index into MixerInsert::automation, -1 on track rows.
        double y = 0.0, h = 0.0;   ///< Unscrolled.
    };

    [[nodiscard]] double tickWidth() const { return barWidth_ / static_cast<double>(core::kBarTicks); }
    [[nodiscard]] double xOf(double tick) const;
    void layoutRows();
    [[nodiscard]] const Row* rowAt(double y) const;
    [[nodiscard]] QRectF trackRect(int track) const;   ///< Head and lane of a track.
    [[nodiscard]] double tickAt(double x) const;
    [[nodiscard]] int trackAt(double y) const;   ///< -1 below the last track.
    [[nodiscard]] core::Ticks snapped(double tick, bool floor) const;
    [[nodiscard]] QRectF clipRect(const core::Clip& c) const;
    [[nodiscard]] int clipAt(const QPointF& pos, Edge* edge) const;
    [[nodiscard]] QRectF laneRect() const;
    void drawClip(QPainter& p, const core::Clip& c, bool selected);
    void placePattern(const QPointF& pos);
    void slice(int clip, double tick, core::Ticks grid);
    void openClip(int index);
    void press(const QMouseEvent& e);
    void move(const QMouseEvent& e);
    void clipMenu(int index, double tick, QPoint at);
    void timelineMenu(const QPointF& pos, QPoint at);
    void addInsertActions(QMenu& menu, int at);
    void addTrackActions(QMenu& menu, int track);
    void automationMenu(QMenu& menu, int insert);
    void insertAudio(const std::string& source, int track, core::Ticks start);
    void renameTrack(int track);
    void paintHead(QPainter& p, int track);
    void paintLane(QPainter& p, const Row& row);
    void paintLaneHead(QPainter& p, const Row& row);
    void lanePress(const Row& row, const QMouseEvent& e);
    void laneMove(const QMouseEvent& e);

    Studio& s_;
    Tool tool_ = Tool::Paint;
    double barWidth_ = 72.0;
    core::Ticks snap_ = core::kBarTicks;
    std::vector<Row> rows_;
    std::set<int> folded_;     ///< Strips whose lanes are hidden.
    std::set<int> selected_;
    Drag drag_ = Drag::None;
    QPointF from_;
    std::vector<core::Clip> before_;
    int grabbed_ = -1;
    Row laneRow_;              ///< The lane and point being dragged.
    int point_ = -1;
    QRectF band_;
    QString merge_;
    int gesture_ = 0;
    double lastX_ = -1;
    core::Ticks loopFrom_ = 0;
};

} // namespace freestudio::app
