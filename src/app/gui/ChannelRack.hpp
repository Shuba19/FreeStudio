#pragma once

#include "Surface.hpp"
#include "Studio.hpp"

#include <array>

namespace freestudio::app {

/// The channel rack: one row per channel with mute, pan, volume, routing and 1/16 step buttons.
class ChannelRack final : public Surface {
    Q_OBJECT
public:
    explicit ChannelRack(Studio& studio, QWidget* parent = nullptr);
    [[nodiscard]] QSize sizeHint() const override;

Q_SIGNALS:
    void openPianoRoll();

protected:
    void paint(QPainter& p) override;
    void paintOverlay(QPainter& p) override;
    void backgroundPress(QMouseEvent& e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dragMoveEvent(QDragMoveEvent* e) override;
    void dragLeaveEvent(QDragLeaveEvent*) override;
    void dropEvent(QDropEvent* e) override;

private:
    void rowMenu(int index, QPoint at);
    void paintSteps(QPainter& p, int index, const QRectF& area, int playStep);
    void setStep(int index, int step, bool on);
    [[nodiscard]] QRectF lightRect(int row) const;
    [[nodiscard]] int rowAt(double y) const;
    void refresh();

    Studio& s_;
    int dropRow_ = -2;   // -2 = nothing dragged over, -1 = below the last row
    int lastStep_ = -1;
    std::array<std::uint32_t, studio::StudioNode::kMaxChannels> seen_{};
    std::array<float, studio::StudioNode::kMaxChannels> flash_{};
};

/// The strip under the rack with the selected channel's sound settings.
class ChannelInspector final : public Surface {
    Q_OBJECT
public:
    explicit ChannelInspector(Studio& studio, QWidget* parent = nullptr);

protected:
    void paint(QPainter& p) override;

private:
    Studio& s_;
};

} // namespace freestudio::app
