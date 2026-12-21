#include "Mixer.hpp"

#include "StripKnob.hpp"

#include <QScrollArea>
#include <QScrollBar>
#include <QInputDialog>
#include <QMenu>
#include <QMouseEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace freestudio::app {

namespace {
constexpr double kStrip = 70, kGap = 5;
double meterTop(const QRectF& strip) { return strip.top() + 148; }

/// Meter position of a level: -48 dBFS at the bottom, 0 at the top.
double meterPosition(float level)
{
    return level < 1e-5f ? 0.0 : std::clamp(1.0 + 20.0 * std::log10(static_cast<double>(level)) / 48.0, 0.0, 1.0);
}
} // namespace

Mixer::Mixer(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    resizeToFit();
    connect(&s_, &Studio::projectChanged, this, &Mixer::resizeToFit);
    connect(&s_, &Studio::selectionChanged, this, [this] {
        update();
        if (std::exchange(shown_, s_.insert()) == s_.insert())
            return;
        for (auto* w = parentWidget(); w; w = w->parentWidget())
            if (auto* area = qobject_cast<QScrollArea*>(w)) {   // a new track's strip is at the far end
                const auto r = stripRect(s_.insert());
                area->ensureVisible(static_cast<int>(r.center().x()), area->verticalScrollBar()->value(), static_cast<int>(r.width() / 2) + 8, 0);
                break;
            }
    });
    setCached(true);
    connect(&s_, &Studio::tick, this, &Mixer::refresh);
}

void Mixer::resizeToFit()
{
    setMinimumSize(static_cast<int>(static_cast<double>(s_.project().mixer.size()) * (kStrip + kGap) + 16), 264);
    update();
}

void Mixer::refresh()
{
    bool dirty = false;
    const auto& strips = s_.project().mixer;
    for (std::size_t i = 0; i < std::min(strips.size(), meters_.size()); ++i)
        for (int c = 0; c < 2; ++c) {
            auto& m = meters_[i];
            const float peak = s_.node().takePeak(static_cast<int>(i), c);
            const float was = m.level[c];
            m.level[c] = std::max(peak, was * 0.78f);
            if (m.level[c] < 1e-4f)
                m.level[c] = 0;
            if (m.level[c] >= m.hold[c]) {
                m.hold[c] = m.level[c];
                m.age[c] = 0;
            } else if (++m.age[c] > 25) {
                m.hold[c] *= 0.86f;
            }
            dirty = dirty || m.level[c] != was || m.hold[c] > 1e-3f;
        }
    const bool moving = s_.songMode() && s_.playing() && std::any_of(strips.begin(), strips.end(), [](const auto& m) {
        return std::any_of(m.automation.begin(), m.automation.end(), [](const auto& l) { return l.enabled && l.points.size() > 1; });
    });
    if (moving)
        update();   // automated pots and faders follow the song
    else if (dirty)
        updateOverlay();
}

void Mixer::strip(QPainter& p, int i, const QRectF& r)
{
    const auto& t = theme();
    const auto& m = s_.project().mixer[static_cast<std::size_t>(i)];
    const QColor color = rgb(m.color);
    const bool selected = i == s_.insert(), bus = i == core::kReverbInsert || i == core::kDelayInsert;
    if (selected) {
        p.setPen(QPen(withAlpha(t.accent, 0.18), 4));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r, 9, 9);
    }
    p.setPen(QPen(selected ? withAlpha(t.accent, 0.75) : t.line, 1));
    p.setBrush(i == 0 ? mix(t.bg0, t.bg3, 0.6) : t.bg0);
    p.drawRoundedRect(r, 9, 9);

    auto& body = zone(r, qs(m.name) + ": click to show its effect chain");
    body.press = [this, i](const QMouseEvent&) { s_.selectInsert(i); };
    body.menu = [this, i](QPoint at) {
        s_.selectInsert(i);
        QMenu menu(this);
        menu.addAction("Rename…", this, [this, i] {
            bool ok = false;
            const auto name = QInputDialog::getText(this, "Rename insert", "Name", QLineEdit::Normal,
                                                    qs(s_.project().mixer[static_cast<std::size_t>(i)].name), &ok).trimmed();
            if (ok && !name.isEmpty())
                s_.editInsert(i, "Rename insert", [&](core::MixerInsert& x) { x.name = name.toStdString(); });
        });
        menu.addAction("Reset strip", this, [this, i] {
            s_.editInsert(i, "Reset strip", [](core::MixerInsert& x) {
                for (const auto& info : core::stripParams())
                    x.*info.field = info.fallback;
                x.muted = x.solo = false;
            });
        });
        menu.exec(at);
    };

    const double cx = r.center().x();
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(r.left() + 7, r.top() + 6, r.width() - 14, 4), 2, 2);
    p.setPen(t.text);
    p.setFont(t.ui(10.5, QFont::DemiBold));
    p.drawText(QRectF(r.left() + 2, r.top() + 13, r.width() - 4, 14), Qt::AlignCenter,
               p.fontMetrics().elidedText(qs(m.name), Qt::ElideRight, static_cast<int>(r.width()) - 5));

    // Effects: one bar each, up to four
    const auto& board = s_.node().rig(i);
    const auto count = board.size() + m.plugins.size();
    double y = r.top() + 30;
    for (std::size_t k = 0; k < 4; ++k) {
        const QRectF b(r.left() + 7, y + static_cast<double>(k) * 6.5, r.width() - 14, 4.5);
        const bool used = k < count;
        const bool off = used && (k < board.size() ? board.at(k).bypassed() : m.plugins[k - board.size()].bypassed);
        p.setPen(Qt::NoPen);
        p.setBrush(!used ? t.bg3 : off ? t.dim : k < board.size() ? mix(t.accent, t.bg0, 0.2) : mix(t.accent2, t.bg0, 0.2));
        p.drawRoundedRect(b, 2, 2);
    }
    y += 30;

    using P = core::StripParam;
    const auto pot = [&](P param, double x, double top, double size, const QColor& c, bool bipolar) {
        const QRectF at(x - size / 2, top, size, size);
        knob(p, at, stripKnob(s_, i, param), c, bipolar);
        if (const auto* l = m.lane(param)) {   // a dot marks automation, hollow when it is off
            p.setPen(QPen(t.accent2, 1));
            p.setBrush(l->enabled ? QBrush(t.accent2) : Qt::NoBrush);
            p.drawEllipse(QPointF(at.right(), at.top() + 1), 2, 2);
        }
    };
    const auto label = [&](double x, double top, const char* text) {
        p.setFont(t.ui(7.5));
        p.setPen(t.dim);
        p.drawText(QRectF(x - 16, top, 32, 9), Qt::AlignCenter, text);
    };
    const double column = 21;
    pot(P::Gain, cx - column, y, 16, t.text, true);
    pot(P::Drive, cx, y, 16, rgb(0xff8a5c), false);
    pot(P::Filter, cx + column, y, 16, t.gold, true);
    label(cx - column, y + 16, "GAIN");
    label(cx, y + 16, "SAT");
    label(cx + column, y + 16, "FILT");
    y += 28;
    pot(P::Pan, cx, y, 18, color, true);
    label(cx - column - 1, y + 5, "PAN");
    y += 22;
    if (i != 0 && !bus) {
        label(cx - column - 1, y + 4, "REV");
        pot(P::ReverbSend, cx, y, 15, rgb(0x5ec8ff), false);
        pot(P::ReverbPan, cx + column, y, 15, rgb(0x5ec8ff), true);
        y += 18;
        label(cx - column - 1, y + 4, "DLY");
        pot(P::DelaySend, cx, y, 15, t.gold, false);
        pot(P::DelayPan, cx + column, y, 15, t.gold, true);
    } else {
        p.setFont(t.ui(8.5));
        p.setPen(t.dim);
        p.drawText(QRectF(r.left(), y + 10, r.width(), 14), Qt::AlignCenter, i == 0 ? "OUTPUT" : "SEND BUS");
    }
    y = meterTop(r);

    // Fader; the meters beside it are in paintOverlay()
    const double bottom = r.bottom() - 26;
    const double fx = r.left() + 48, travel = bottom - y - 12;
    p.setPen(t.line2);
    p.setBrush(t.lcd);
    p.drawRoundedRect(QRectF(fx - 2, y, 4, bottom - y), 2, 2);
    p.setPen(t.dim);
    p.drawLine(QPointF(fx - 7, y + 6 + travel * 0.2), QPointF(fx + 7, y + 6 + travel * 0.2));   // 0 dB
    const double cap = y + 6 + travel * (1.0 - s_.stripValue(i, P::Volume));
    QLinearGradient cg(0, cap - 6, 0, cap + 6);
    cg.setColorAt(0, QColor(0xe9, 0xed, 0xf5));
    cg.setColorAt(1, QColor(0x9a, 0xa3, 0xb5));
    p.setPen(QPen(withAlpha(Qt::black, 0.6), 1));
    p.setBrush(cg);
    p.drawRoundedRect(QRectF(fx - 11, cap - 6, 22, 12), 3, 3);
    p.fillRect(QRectF(fx - 8, cap - 1, 16, 2), QColor(0x33, 0x33, 0x33));
    auto v = stripKnob(s_, i, P::Volume);
    v.dragPixels = std::max(40.0, travel);
    param(QRectF(fx - 13, y, 26, bottom - y), v);

    p.setFont(t.ui(9, QFont::Bold));
    button(p, QRectF(r.left() + 8, r.bottom() - 21, 20, 15), "M", m.muted,
           [this, i] { s_.editInsert(i, "Mute insert", [](core::MixerInsert& x) { x.muted = !x.muted; }); }, "Mute", ButtonLook::Plain, Icon::None, t.gold);
    if (i != 0 && !bus)
        button(p, QRectF(r.right() - 28, r.bottom() - 21, 20, 15), "S", m.solo,
               [this, i] { s_.editInsert(i, "Solo insert", [](core::MixerInsert& x) { x.solo = !x.solo; }); }, "Solo");
}

QRectF Mixer::stripRect(int i) const
{
    return {8.5 + i * (kStrip + kGap) + (i > 0 ? 4 : 0), 8.5, kStrip, std::min(height() - 16.0, 420.0)};
}

void Mixer::paint(QPainter& p)
{
    for (int i = 0; i < static_cast<int>(s_.project().mixer.size()); ++i)
        strip(p, i, stripRect(i));
}

void Mixer::paintOverlay(QPainter& p)
{
    const auto& t = theme();
    for (std::size_t i = 0; i < std::min(s_.project().mixer.size(), meters_.size()); ++i) {
        const auto r = stripRect(static_cast<int>(i));
        const auto& meter = meters_[i];
        const double y = meterTop(r), bottom = r.bottom() - 26;
        for (int c = 0; c < 2; ++c) {
            const QRectF b(r.left() + 11 + c * 8, y, 5, bottom - y);
            p.setPen(Qt::NoPen);
            p.setBrush(t.bg3);
            p.drawRoundedRect(b, 2, 2);
            const double level = meterPosition(meter.level[c]);
            if (level > 0) {
                QLinearGradient g(b.bottomLeft(), b.topLeft());
                g.setColorAt(0, mix(t.accent, t.bg0, 0.25));
                g.setColorAt(0.62, rgb(0x9be15d));
                g.setColorAt(0.85, rgb(0xffd166));
                g.setColorAt(1, rgb(0xff5f6d));
                p.setBrush(g);
                p.drawRoundedRect(QRectF(b.left(), b.bottom() - b.height() * level, b.width(), b.height() * level), 2, 2);
            }
            if (const double hold = meterPosition(meter.hold[c]); hold > 0.01)
                p.fillRect(QRectF(b.left(), b.bottom() - b.height() * hold, b.width(), 1.5), meter.hold[c] >= 1.0f ? rgb(0xff5f6d) : t.text);
        }
    }
}

} // namespace freestudio::app
