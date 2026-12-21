#include "Surface.hpp"

#include <QHelpEvent>
#include <QInputDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QPainterPath>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <memory>

namespace freestudio::app {

std::function<void(const QString&, const QString&)> g_midiLearn;

void drawIcon(QPainter& p, const QRectF& r, Icon icon, const QColor& color)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QPointF c = r.center();
    const double s = std::min(r.width(), r.height()) / 2.0;
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    switch (icon) {
    case Icon::Play: {
        QPainterPath path;
        path.moveTo(c.x() - s * 0.7, c.y() - s);
        path.lineTo(c.x() + s, c.y());
        path.lineTo(c.x() - s * 0.7, c.y() + s);
        path.closeSubpath();
        p.drawPath(path);
        break;
    }
    case Icon::Pause:
        p.drawRect(QRectF(c.x() - s * 0.8, c.y() - s, s * 0.55, s * 2));
        p.drawRect(QRectF(c.x() + s * 0.25, c.y() - s, s * 0.55, s * 2));
        break;
    case Icon::Stop: p.drawRoundedRect(QRectF(c.x() - s * 0.85, c.y() - s * 0.85, s * 1.7, s * 1.7), 2, 2); break;
    case Icon::Record: p.drawEllipse(c, s * 0.9, s * 0.9); break;
    case Icon::Rewind: {
        p.drawRect(QRectF(c.x() - s, c.y() - s, s * 0.32, s * 2));
        QPainterPath path;
        path.moveTo(c.x() + s, c.y() - s);
        path.lineTo(c.x() - s * 0.55, c.y());
        path.lineTo(c.x() + s, c.y() + s);
        path.closeSubpath();
        p.drawPath(path);
        break;
    }
    case Icon::Loop: {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolyline(QPolygonF{{c.x() - s, c.y() - s * 0.35}, {c.x() + s, c.y() - s * 0.35}, {c.x() + s * 0.55, c.y() - s * 0.8}});
        p.drawPolyline(QPolygonF{{c.x() + s, c.y() + s * 0.35}, {c.x() - s, c.y() + s * 0.35}, {c.x() - s * 0.55, c.y() + s * 0.8}});
        break;
    }
    case Icon::Metronome:
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolygon(QPolygonF{{c.x() - s * 0.35, c.y() - s}, {c.x() + s * 0.35, c.y() - s}, {c.x() + s * 0.8, c.y() + s}, {c.x() - s * 0.8, c.y() + s}});
        p.drawLine(QPointF(c.x(), c.y() + s * 0.5), QPointF(c.x() + s * 0.8, c.y() - s * 0.7));
        break;
    case Icon::Plus:
        p.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(c.x() - s, c.y()), QPointF(c.x() + s, c.y()));
        p.drawLine(QPointF(c.x(), c.y() - s), QPointF(c.x(), c.y() + s));
        break;
    case Icon::None: break;
    }
    p.restore();
}

void drawKnob(QPainter& p, const QRectF& r, double v, const QColor& color, bool bipolar, const QColor& face, const QColor& track)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    v = std::clamp(v, 0.0, 1.0);
    const double size = std::min(r.width(), r.height());
    const double w = std::max(2.0, size * 0.11);
    const QRectF ring = QRectF(r.center().x() - size / 2, r.center().y() - size / 2, size, size).adjusted(w / 2, w / 2, -w / 2, -w / 2);
    const auto arc = [&](double from, double to, const QColor& c) {   // 0..1 along the 270 degree sweep
        p.setPen(QPen(c, w, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(ring, qRound((225.0 - 270.0 * from) * 16), qRound(-270.0 * (to - from) * 16));
    };
    p.setBrush(Qt::NoBrush);
    arc(0, 1, track.isValid() ? track : theme().line2);
    if (bipolar)
        arc(std::min(0.5, v), std::max(0.5, v) + 0.002, color);
    else
        arc(0, v + 0.002, color);
    p.setPen(Qt::NoPen);
    p.setBrush(face.isValid() ? face : mix(theme().bg3, theme().text, 0.06));
    const double inner = size / 2 - w * 1.7;
    p.drawEllipse(r.center(), inner, inner);
    const double angle = (135.0 + 270.0 * v) * M_PI / 180.0;
    p.setPen(QPen(face.isValid() ? Qt::white : theme().text, std::max(1.4, size * 0.07), Qt::SolidLine, Qt::RoundCap));
    p.drawLine(r.center(), r.center() + QPointF(std::cos(angle), std::sin(angle)) * inner * 0.85);
    p.restore();
}

void drawShadowedNote(QPainter& p, const QRectF& r, const QColor& c, bool selected)
{
    p.setPen(QPen(selected ? theme().text : withAlpha(Qt::black, 0.4), selected ? 1.4 : 1.0));
    p.setBrush(selected ? mix(c, Qt::white, 0.65) : c);
    p.drawRoundedRect(r, 3, 3);
}

Surface::Surface(QWidget* parent) : QWidget(parent)
{
    setMouseTracking(true);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, &Surface::update);
}

Surface::Zone& Surface::zone(const QRectF& r, const QString& tip)
{
    zones_.push_back({});
    zones_.back().rect = r;
    zones_.back().tip = tip;
    return zones_.back();
}

void Surface::param(const QRectF& r, const Param& v, bool vertical)
{
    const auto show = v.text ? v.text : [](double x) { return QString::number(x, 'f', 2); };
    auto& z = zone(r, v.name + ": " + show(v.value));
    z.cursor = vertical ? Qt::SizeVerCursor : Qt::SizeHorCursor;
    struct Drag {
        double raw;
        QPointF last;
    };
    auto drag = std::make_shared<Drag>();
    z.press = [drag, v](const QMouseEvent& e) { *drag = {v.value, e.globalPosition()}; };
    z.move = [this, drag, v, vertical, show](const QMouseEvent& e) {
        const QPointF d = e.globalPosition() - drag->last;
        drag->last = e.globalPosition();
        const double fine = e.modifiers() & Qt::ShiftModifier ? 0.15 : 1.0;
        drag->raw = std::clamp(drag->raw + (vertical ? -d.y() : d.x()) / v.dragPixels * (v.max - v.min) * fine, v.min, v.max);
        v.set(drag->raw);
        QToolTip::showText(e.globalPosition().toPoint() + QPoint(14, -34), v.name + ": " + show(drag->raw), this);
    };
    const auto type = [this, v] {
        bool ok = false;
        const double x = QInputDialog::getDouble(this, v.name, v.name, v.value, v.min, v.max, 3, &ok);
        if (ok)
            v.set(x);
    };
    z.doubleClick = [v, type](const QMouseEvent&) {
        if (v.typeOnDoubleClick)
            type();
        else
            v.set(v.fallback);
    };
    z.wheel = [v](int steps) { v.set(std::clamp(v.value + steps * (v.step > 0 ? v.step : (v.max - v.min) / 50.0), v.min, v.max)); };
    z.menu = [this, v, type](QPoint at) {
        QMenu m(this);
        m.addAction("Type a value…", this, type);
        m.addAction("Reset", this, [v] { v.set(v.fallback); });
        if (v.automate || (!v.target.isEmpty() && g_midiLearn))
            m.addSeparator();
        if (v.automate)
            m.addAction("Automate in the timeline", this, v.automate);
        if (!v.target.isEmpty() && g_midiLearn) {
            m.addAction("Learn MIDI control…", this, [v] { g_midiLearn(v.target, v.name); });
        }
        m.exec(at);
    };
}

void Surface::knob(QPainter& p, const QRectF& r, const Param& v, const QColor& color, bool bipolar)
{
    drawKnob(p, r, v.max > v.min ? (v.value - v.min) / (v.max - v.min) : 0.0, color, bipolar);
    param(r.adjusted(-2, -2, 2, 2), v);
}

void Surface::button(QPainter& p, const QRectF& r, const QString& label, bool on, std::function<void()> click,
                     const QString& tip, ButtonLook look, Icon icon, const QColor& onColor)
{
    const auto& t = theme();
    const QColor lit = onColor.isValid() ? onColor : t.accent;
    const bool hover = r.contains(mouse_);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const double radius = look == ButtonLook::Chip ? r.height() / 2 : std::min(6.0, r.height() / 3);
    if (look != ButtonLook::Bare || on || hover) {
        p.setPen(QPen(on ? lit : hover ? t.mute : t.line2, 1));
        p.setBrush(on ? lit : t.bg3);
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }
    const QColor ink = on ? (lit.lightnessF() > 0.45f ? t.bg0 : QColor(Qt::white)) : hover ? t.text : t.mute;
    if (icon != Icon::None) {
        const double s = std::min(r.width(), r.height()) * 0.36;
        drawIcon(p, QRectF(r.center().x() - s / 2 * 1.1, r.center().y() - s / 2, s * 1.1, s), icon, ink);
    } else {
        p.setPen(ink);
        p.drawText(r, Qt::AlignCenter, label);
    }
    p.restore();
    auto& z = zone(r, tip);
    z.cursor = Qt::PointingHandCursor;
    z.press = [click = std::move(click)](const QMouseEvent& e) {
        if (e.button() == Qt::LeftButton && click)
            click();
    };
}

Surface::Zone* Surface::hit(const QPointF& pos)
{
    for (auto it = zones_.rbegin(); it != zones_.rend(); ++it)   // the last one drawn is on top
        if (it->rect.contains(pos))
            return &*it;
    return nullptr;
}

void Surface::paintEvent(QPaintEvent*)
{
    const auto draw = [this](QPainter& p) {
        zones_.clear();
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(theme().ui());
        paint(p);
    };
    QPainter p(this);
    if (!cached_) {
        draw(p);
        return;
    }
    const QSize pixels = size() * devicePixelRatioF();
    if (stale_ || cache_.size() != pixels) {
        stale_ = false;
        if (cache_.size() != pixels)
            cache_ = QPixmap(pixels);
        cache_.setDevicePixelRatio(devicePixelRatioF());
        cache_.fill(Qt::transparent);
        QPainter c(&cache_);
        draw(c);
    }
    p.drawPixmap(0, 0, cache_);
    p.setRenderHint(QPainter::Antialiasing);
    paintOverlay(p);
}

void Surface::mousePressEvent(QMouseEvent* e)
{
    mouse_ = e->position();
    const auto* z = hit(e->position());
    if (!z) {
        backgroundPress(*e);
        return;
    }
    const Zone copy = *z;   // the callback may repaint or open a dialog
    if (e->button() == Qt::RightButton && copy.menu) {
        copy.menu(e->globalPosition().toPoint());
        return;
    }
    dragging_ = true;
    active_ = copy;
    if (copy.press)
        copy.press(*e);
    update();
}

void Surface::mouseMoveEvent(QMouseEvent* e)
{
    mouse_ = e->position();
    if (dragging_) {
        if (active_.move && e->buttons() != Qt::NoButton)
            active_.move(*e);
        return;
    }
    if (const auto* z = hit(e->position())) {
        setCursor(z->cursor);
        update();
    } else {
        unsetCursor();
        backgroundMove(*e);
    }
}

void Surface::mouseReleaseEvent(QMouseEvent* e)
{
    if (dragging_) {
        dragging_ = false;
        const Zone z = std::move(active_);
        active_ = {};
        if (z.release)
            z.release(*e);
        update();
        return;
    }
    backgroundRelease(*e);
}

void Surface::mouseDoubleClickEvent(QMouseEvent* e)
{
    const auto* z = hit(e->position());
    if (!z) {
        backgroundDoubleClick(*e);
        return;
    }
    if (e->button() == Qt::LeftButton && z->doubleClick) {
        const auto f = z->doubleClick;
        f(*e);
    } else {
        mousePressEvent(e);   // fast clicking on a button counts every click
    }
}

void Surface::wheelEvent(QWheelEvent* e)
{
    const auto* z = hit(e->position());
    if (!z || !z->wheel || e->modifiers() & Qt::ControlModifier) {
        e->ignore();
        return;
    }
    wheelRest_ += e->angleDelta().y();
    const int steps = wheelRest_ / 120;   // touchpads send small pieces
    wheelRest_ -= steps * 120;
    if (steps != 0) {
        const auto f = z->wheel;
        f(steps);
        update();
    }
    e->accept();
}

void Surface::leaveEvent(QEvent*)
{
    mouse_ = {-1, -1};
    update();
}

bool Surface::event(QEvent* e)
{
    if (e->type() == QEvent::ToolTip) {
        auto* h = static_cast<QHelpEvent*>(e);
        const auto* z = hit(h->pos());
        if (z && !z->tip.isEmpty())
            QToolTip::showText(h->globalPos(), z->tip, this, z->rect.toRect());
        else
            QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

} // namespace freestudio::app
