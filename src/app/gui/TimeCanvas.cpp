#include "TimeCanvas.hpp"

#include <QWheelEvent>

#include <cmath>

namespace freestudio::app {

TimeCanvas::TimeCanvas(QWidget* parent) : Surface(parent)
{
    h_ = new QScrollBar(Qt::Horizontal);
    v_ = new QScrollBar(Qt::Vertical);
    setFocusPolicy(Qt::ClickFocus);
    for (auto* b : {h_, v_})
        connect(b, &QScrollBar::valueChanged, this, &Surface::update);
}

QWidget* TimeCanvas::frame()
{
    if (!frame_) {
        frame_ = new QWidget;
        auto* g = new QGridLayout(frame_);
        g->setContentsMargins(0, 1, 1, 1);
        g->setSpacing(0);
        g->addWidget(this, 0, 0);
        g->addWidget(v_, 0, 1);
        g->addWidget(h_, 1, 0);
        g->setRowStretch(0, 1);
        g->setColumnStretch(0, 1);
    }
    return frame_;
}

void TimeCanvas::setExtent(double cw, double ch, double vw, double vh)
{
    const auto apply = [](QScrollBar* b, double content, double view) {
        b->setRange(0, std::max(0, static_cast<int>(std::ceil(content - view))));
        b->setPageStep(std::max(1, static_cast<int>(view)));
        b->setSingleStep(24);
    };
    apply(h_, cw, vw);
    apply(v_, ch, vh);
}

void TimeCanvas::scrollTo(double x, double y)
{
    h_->setValue(static_cast<int>(x));
    v_->setValue(static_cast<int>(y));
}

void TimeCanvas::wheelEvent(QWheelEvent* e)
{
    if (e->modifiers() & Qt::ControlModifier) {
        const int d = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
        zoom(std::pow(1.0015, d), e->position().x());
        e->accept();
        return;
    }
    Surface::wheelEvent(e);
    if (e->isAccepted())
        return;
    const bool sideways = e->modifiers() & Qt::ShiftModifier;
    const QPoint d = e->pixelDelta().isNull() ? e->angleDelta() / 2 : e->pixelDelta();
    h_->setValue(h_->value() - (sideways && d.x() == 0 ? d.y() : d.x()));
    if (!sideways)
        v_->setValue(v_->value() - d.y());
    e->accept();
}

} // namespace freestudio::app
