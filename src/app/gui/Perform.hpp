#pragma once

#include "Panel.hpp"
#include "Studio.hpp"
#include "Surface.hpp"

#include <array>

namespace freestudio::app {

/// The 4x4 pads, laid out like the hardware: pad 1 is bottom left.
class PadsView final : public Surface {
    Q_OBJECT
public:
    explicit PadsView(Studio& studio, QWidget* parent = nullptr);

protected:
    void paint(QPainter& p) override;

private:
    void refresh();
    Studio& s_;
    std::array<float, 16> glow_{};
    std::array<std::uint32_t, studio::StudioNode::kMaxChannels> seen_{};
    studio::StudioNode::PadStatus status_;
    int rate_ = 3;   // 1/16
};

/// The scratch deck: drag the record, or let a timecode vinyl drive it.
class DeckView final : public Surface {
    Q_OBJECT
public:
    explicit DeckView(Studio& studio, QWidget* parent = nullptr);
    void addChips(Panel& panel);
    void load(const std::string& source);

protected:
    void paint(QPainter& p) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    void reload();
    Studio& s_;
    Panel* panel_ = nullptr;
    std::string source_ = "builtin:vox";
    std::shared_ptr<const studio::Sample> sample_;
    QString timecode_;   ///< Format ID, empty = mouse and motor.
    double grab_ = 0.0, lastAngle_ = 0.0;
    double lastDrawn_ = -1.0;
    float lastLevel_ = 0.0f;
};

} // namespace freestudio::app
