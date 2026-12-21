#include "Mixer.hpp"

#include <QInputDialog>
#include <QMenu>
#include <QMouseEvent>

#include <algorithm>
#include <cmath>

namespace freestudio::app {

namespace {
constexpr double kStrip = 60, kGap = 5;
double meterTop(const QRectF& strip) { return strip.top() + 113; }

/// Meter position of a level: -48 dBFS at the bottom, 0 at the top.
double meterPosition(float level)
{
    return level < 1e-5f ? 0.0 : std::clamp(1.0 + 20.0 * std::log10(static_cast<double>(level)) / 48.0, 0.0, 1.0);
}
QString db(double v)
{
    const auto d = static_cast<double>(core::faderDb(static_cast<float>(v)));
    return v <= 0.001 ? QString("−∞ dB") : QString("%1%2 dB").arg(d >= 0 ? "+" : "").arg(d, 0, 'f', 1);
}
QString percent(double v) { return QString("%1%").arg(std::lround(v * 100)); }
} // namespace

Mixer::Mixer(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    setMinimumSize(static_cast<int>(core::kInsertCount * (kStrip + kGap) + 16), 232);
    connect(&s_, &Studio::projectChanged, this, &Surface::update);
    connect(&s_, &Studio::selectionChanged, this, &Surface::update);
    setCached(true);
    connect(&s_, &Studio::tick, this, &Mixer::refresh);
}

void Mixer::refresh()
{
    bool dirty = false;
    for (std::size_t i = 0; i < meters_.size(); ++i)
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
    if (dirty)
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
                x.volume = 0.8f;
                x.pan = x.reverbSend = x.delaySend = 0;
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

    const auto key = QString("mix%1").arg(i);
    const auto target = QString("mixer/%1/").arg(i);
    const auto edit = [this, i, key](const char* label, float core::MixerInsert::*field) {
        return [=, this](double v) {
            s_.editInsert(i, label, [&](core::MixerInsert& x) { x.*field = static_cast<float>(v); }, key + label);
        };
    };
    knob(p, QRectF(cx - 10, y, 20, 20),
         {"Pan", static_cast<double>(m.pan), -1, 1, 0, edit("Pan", &core::MixerInsert::pan),
          [](double v) { return std::abs(v) < 0.01 ? QString("centre") : QString("%1% %2").arg(std::lround(std::abs(v) * 100)).arg(v < 0 ? "left" : "right"); },
          target + "pan"}, color, true);
    y += 24;
    if (i != 0 && !bus) {
        knob(p, QRectF(cx - 22, y, 16, 16), {"Send to reverb", static_cast<double>(m.reverbSend), 0, 1, 0,
             edit("Reverb send", &core::MixerInsert::reverbSend), percent, target + "reverb"}, rgb(0x5ec8ff));
        knob(p, QRectF(cx + 6, y, 16, 16), {"Send to delay", static_cast<double>(m.delaySend), 0, 1, 0,
             edit("Delay send", &core::MixerInsert::delaySend), percent, target + "delay"}, t.gold);
        p.setFont(t.ui(7.5));
        p.setPen(t.dim);
        p.drawText(QRectF(cx - 28, y + 16, 28, 9), Qt::AlignCenter, "REV");
        p.drawText(QRectF(cx, y + 16, 28, 9), Qt::AlignCenter, "DLY");
    } else {
        p.setFont(t.ui(8.5));
        p.setPen(t.dim);
        p.drawText(QRectF(r.left(), y + 4, r.width(), 14), Qt::AlignCenter, i == 0 ? "OUTPUT" : "SEND BUS");
    }
    y = meterTop(r);

    // Fader; the meters beside it are in paintOverlay()
    const double bottom = r.bottom() - 26;
    const double fx = r.left() + 42, travel = bottom - y - 12;
    p.setPen(t.line2);
    p.setBrush(t.lcd);
    p.drawRoundedRect(QRectF(fx - 2, y, 4, bottom - y), 2, 2);
    p.setPen(t.dim);
    p.drawLine(QPointF(fx - 7, y + 6 + travel * 0.2), QPointF(fx + 7, y + 6 + travel * 0.2));   // 0 dB
    const double cap = y + 6 + travel * (1.0 - static_cast<double>(m.volume));
    QLinearGradient cg(0, cap - 6, 0, cap + 6);
    cg.setColorAt(0, QColor(0xe9, 0xed, 0xf5));
    cg.setColorAt(1, QColor(0x9a, 0xa3, 0xb5));
    p.setPen(QPen(withAlpha(Qt::black, 0.6), 1));
    p.setBrush(cg);
    p.drawRoundedRect(QRectF(fx - 11, cap - 6, 22, 12), 3, 3);
    p.fillRect(QRectF(fx - 8, cap - 1, 16, 2), QColor(0x33, 0x33, 0x33));
    Param v{"Volume", static_cast<double>(m.volume), 0, 1, 0.8, edit("Volume", &core::MixerInsert::volume), db, target + "volume"};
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
    for (std::size_t i = 0; i < meters_.size(); ++i) {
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
