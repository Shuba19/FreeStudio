#pragma once

#include "Panel.hpp"
#include "Studio.hpp"
#include "Surface.hpp"

namespace freestudio::app {

/// The selected insert's effect chain drawn as pedals, amp heads, cabinets and plugin boxes.
class RigView final : public Surface {
    Q_OBJECT
public:
    explicit RigView(Studio& studio, QWidget* parent = nullptr);
    void addChips(Panel& panel);

protected:
    void paint(QPainter& p) override;
    void paintOverlay(QPainter& p) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    [[nodiscard]] double layout(double width, std::vector<QRectF>& out) const;
    void relayout();
    void drawDevice(QPainter& p, int slot, const QRectF& r);
    void drawPlugin(QPainter& p, int slot, const QRectF& r);
    void deviceMenu(int slot, QPoint at);
    void addMenu(QPoint at);
    void presetMenu(QPoint at);
    void inputMenu(QPoint at);
    void drawLive(QPainter& p);
    void openPluginControls(int slot);
    [[nodiscard]] std::size_t pluginCount() const;

    Studio& s_;
    std::vector<QRectF> boxes_;
    int moving_ = -1;
    QRectF meter_;        ///< Input level, in the live strip.
    float level_ = 0.0f;
};

} // namespace freestudio::app
