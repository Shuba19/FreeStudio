#pragma once

#include "Surface.hpp"

#include <QGridLayout>
#include <QScrollBar>

namespace freestudio::app {

/// Shared by the piano roll and the playlist: a surface with its own two scroll bars, so its
/// keys, headers and ruler can stay in place while the rest scrolls.
class TimeCanvas : public Surface {
    Q_OBJECT
public:
    explicit TimeCanvas(QWidget* parent = nullptr);
    /// The canvas with its scroll bars, ready to put in a panel.
    QWidget* frame();

protected:
    void setExtent(double contentWidth, double contentHeight, double viewWidth, double viewHeight);
    [[nodiscard]] double scrollX() const { return h_->value(); }
    [[nodiscard]] double scrollY() const { return v_->value(); }
    void scrollTo(double x, double y);
    void wheelEvent(QWheelEvent* e) override;
    /// Ctrl + wheel: zoom around x (in widget coordinates).
    virtual void zoom(double factor, double x) = 0;

    QScrollBar* h_;
    QScrollBar* v_;

private:
    QWidget* frame_ = nullptr;
};

} // namespace freestudio::app
