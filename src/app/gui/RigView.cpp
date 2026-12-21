#include "RigView.hpp"

#include "freestudio/rig/Catalog.hpp"
#include "freestudio/rig/ChainPreset.hpp"
#include "freestudio/rig/Presets.hpp"

#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainterPath>
#include <QScrollArea>
#include <QSlider>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace freestudio::app {

namespace {
constexpr double kPedalW = 92, kPedalH = 134, kAmpW = 370, kCabW = 122, kGap = 12, kMargin = 10, kLiveH = 58;

QString qv(std::string_view s) { return QString::fromUtf8(s.data(), static_cast<int>(s.size())); }

QColor pedalColor(std::string_view category)
{
    struct Entry {
        std::string_view word;
        unsigned color;
    };
    for (const auto& e : {Entry{"gate", 0x5c6784}, Entry{"compressor", 0x2f8cff}, Entry{"boost", 0xd9a441}, Entry{"overdrive", 0x3fa35a},
                          Entry{"distortion", 0xe2524a}, Entry{"fuzz", 0xc2543a}, Entry{"chorus", 0x3b9ec9}, Entry{"phaser", 0xe08a3c},
                          Entry{"tremolo", 0x9a6b4f}, Entry{"delay", 0x1fb58f}, Entry{"reverb", 0x8f7ae8}})
        if (category.find(e.word) != std::string_view::npos)
            return rgb(e.color);
    return rgb(0x6b7694);
}

QString valueText(const rig::ParamInfo& info, double v)
{
    if (info.toggle)
        return v >= 0.5 ? "on" : "off";
    const auto unit = qv(info.unit);
    return QString::number(v, 'f', std::abs(info.max - info.min) > 50 ? 0 : 1) + (unit.isEmpty() ? QString() : " " + unit);
}
} // namespace

RigView::RigView(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    setMinimumWidth(230);
    setCached(true);
    connect(&s_, &Studio::devicesChanged, this, [this] { update(); });
    connect(&s_, &Studio::tick, this, [this] {
        const float now = s_.liveInsert() >= 0 ? s_.node().liveInput.takeInputPeak() : 0.0f;
        const float next = std::max(now, level_ * 0.85f) < 0.001f ? 0.0f : std::max(now, level_ * 0.85f);
        if (std::exchange(level_, next) != next && isVisible())
            updateOverlay();
    });
    connect(&s_, &Studio::projectChanged, this, &RigView::relayout);
    connect(&s_, &Studio::selectionChanged, this, &RigView::relayout);
    relayout();
}

void RigView::addChips(Panel& panel)
{
    auto* preset = panel.addChip("Presets");
    connect(preset, &QPushButton::clicked, this, [this, preset] { presetMenu(preset->mapToGlobal(QPoint(0, preset->height() + 2))); });
    auto* add = panel.addChip("+ Add effect", false, "pink");
    connect(add, &QPushButton::clicked, this, [this, add] { addMenu(add->mapToGlobal(QPoint(0, add->height() + 2))); });
    const auto title = [this, &panel] {
        const int i = s_.insert();
        const auto name = qs(s_.project().mixer[static_cast<std::size_t>(i)].name);
        panel.setTitle(i == 0 ? name : QString("Insert %1 · %2").arg(i).arg(name));
        panel.setSubtitle("Effect chain");
    };
    connect(&s_, &Studio::selectionChanged, &panel, title);
    connect(&s_, &Studio::projectChanged, &panel, title);
    title();
}

std::size_t RigView::pluginCount() const { return s_.project().mixer[static_cast<std::size_t>(s_.insert())].plugins.size(); }

double RigView::layout(double w, std::vector<QRectF>& out) const
{
    out.clear();
    const auto& board = s_.node().rig(s_.insert());
    double x = kMargin, y = kLiveH + kMargin;
    const auto place = [&](double width, double height) {
        width = std::min(width, w - 2 * kMargin);
        if (x > kMargin && x + width > w - kMargin) {
            x = kMargin;
            y += kPedalH + kGap;
        }
        out.emplace_back(x, y, width, height);
        x += width + kGap;
    };
    for (std::size_t i = 0; i < board.size(); ++i) {
        const auto kind = board.at(i).info().kind;
        place(kind == rig::DeviceKind::AmpHead ? kAmpW : kind == rig::DeviceKind::Cabinet ? kCabW : kPedalW, kPedalH);
    }
    for (std::size_t i = 0; i < pluginCount(); ++i)
        place(130, kPedalH);
    return y + kPedalH + kMargin;
}

void RigView::relayout()
{
    setMinimumHeight(static_cast<int>(layout(width(), boxes_)));
    update();
}

void RigView::resizeEvent(QResizeEvent* e)
{
    Surface::resizeEvent(e);
    relayout();
}

void RigView::drawDevice(QPainter& p, int slot, const QRectF& r)
{
    const auto& t = theme();
    const int insert = s_.insert();
    const auto k = static_cast<std::size_t>(slot);
    const auto& dev = s_.node().rig(insert).at(k);
    const auto& info = dev.info();
    const bool on = !dev.bypassed();
    const auto toggle = [this, insert, k] {
        s_.editRig(insert, "Switch effect", [k](rig::Pedalboard& b) { b.at(k).setBypassed(!b.at(k).bypassed()); });
    };

    // The body goes first so knobs and switches end up on top of it.
    auto& body = zone(r, QString("%1: %2\nDrag to move, right-click to remove").arg(qv(info.name), qv(info.description)));
    body.cursor = Qt::OpenHandCursor;
    body.press = [this, slot](const QMouseEvent&) { moving_ = slot; };
    body.release = [this, insert, k](const QMouseEvent& e) {
        moving_ = -1;
        const auto devices = s_.node().rig(insert).size();
        for (std::size_t i = 0; i < devices && i < boxes_.size(); ++i)
            if (i != k && boxes_[i].contains(e.position())) {
                s_.editRig(insert, "Move effect", [&](rig::Pedalboard& b) { b.move(k, i); });
                return;
            }
    };
    body.menu = [this, slot](QPoint at) { deviceMenu(slot, at); };

    const auto control = [&](std::size_t i, const QRectF& kr, const QColor& ring, const QColor& face, const QColor& track) {
        const auto& pi = info.params[i];
        const double v = static_cast<double>(dev.param(i)), lo = static_cast<double>(pi.min), hi = static_cast<double>(pi.max);
        drawKnob(p, kr, (v - lo) / (hi - lo), ring, false, face, track);
        Param prm{qv(pi.name), v, lo, hi, static_cast<double>(pi.defaultValue),
                  [this, insert, k, i, toggleParam = pi.toggle](double n) {
                      s_.editRig(insert, "Turn " + qv(s_.node().rig(insert).at(k).info().params[i].name),
                                 [&](rig::Pedalboard& b) { b.at(k).setParam(i, static_cast<float>(toggleParam ? std::round(n) : n)); },
                                 QString("rig%1/%2/%3").arg(insert).arg(k).arg(i));
                  },
                  [pi](double n) { return valueText(pi, n); }, {}};
        if (pi.toggle)
            prm.step = 1;
        param(kr.adjusted(-3, -3, 3, 3), prm);
    };
    const auto lamp = [&](const QPointF& c, const QColor& color) {
        p.setPen(Qt::NoPen);
        if (on) {
            p.setBrush(withAlpha(color, 0.3));
            p.drawEllipse(c, 8, 8);
        }
        p.setBrush(on ? color : QColor(0x40, 0x18, 0x18));
        p.drawEllipse(c, 4, 4);
    };
    const auto n = info.params.size();

    p.save();
    if (slot == moving_)
        p.setOpacity(0.6);
    if (info.kind == rig::DeviceKind::Pedal) {
        QColor c = pedalColor(info.category);
        if (!on)
            c = mix(c, t.bg2, 0.6);
        QLinearGradient g(r.topLeft(), r.bottomRight());
        g.setColorAt(0, c);
        g.setColorAt(1, mix(c, Qt::black, 0.42));
        p.setPen(QPen(withAlpha(Qt::white, 0.22), 1));
        p.setBrush(g);
        p.drawRoundedRect(r, 10, 10);
        // Two knobs a row, three when there are only three
        const std::size_t columns = n == 4 ? 2 : std::max<std::size_t>(1, std::min<std::size_t>(3, n));
        const double cell = (r.width() - 8) / static_cast<double>(columns), size = columns >= 3 ? 21 : n == 4 ? 19 : 26;
        const double rowH = n == 4 ? 30 : 38;
        for (std::size_t i = 0; i < n; ++i) {
            const double cx = r.left() + 4 + cell * (static_cast<double>(i % columns) + 0.5), cy = r.top() + 17 + rowH * static_cast<double>(i / columns);
            control(i, QRectF(cx - size / 2, cy - size / 2 + 2, size, size), Qt::white, withAlpha(Qt::black, 0.55), withAlpha(Qt::black, 0.35));
            p.setFont(t.ui(7.5, QFont::Bold));
            p.setPen(withAlpha(Qt::white, 0.92));
            p.drawText(QRectF(cx - cell / 2 - 3, cy + size / 2 + 1, cell + 6, 10), Qt::AlignCenter,
                       p.fontMetrics().elidedText(qv(info.params[i].name).toUpper(), Qt::ElideRight, static_cast<int>(cell) + 4));
        }
        p.setPen(Qt::white);
        p.setFont(t.ui(10, QFont::ExtraBold));
        p.drawText(QRectF(r.left(), r.top() + 72, r.width(), 13), Qt::AlignCenter, qv(info.name));
        p.setFont(t.ui(8.5));
        p.setPen(withAlpha(Qt::white, 0.75));
        p.drawText(QRectF(r.left(), r.top() + 84, r.width(), 11), Qt::AlignCenter, qv(info.category));
        const QPointF fs(r.center().x(), r.bottom() - 20);
        QRadialGradient sg(fs - QPointF(4, 5), 20);
        sg.setColorAt(0, QColor(0xf2, 0xf4, 0xf8));
        sg.setColorAt(0.7, QColor(0x8a, 0x92, 0xa3));
        sg.setColorAt(1, QColor(0x4a, 0x50, 0x60));
        p.setPen(QPen(withAlpha(Qt::black, 0.5), 1.5));
        p.setBrush(sg);
        p.drawEllipse(fs, 14, 14);
        lamp(QPointF(r.right() - 16, r.bottom() - 20), rgb(0xff3b3b));
        auto& sw = zone(QRectF(fs.x() - 17, fs.y() - 17, 34, 34), on ? "On: click to bypass" : "Bypassed: click to turn on");
        sw.cursor = Qt::PointingHandCursor;
        sw.press = [toggle](const QMouseEvent&) { toggle(); };
    } else {
        const bool amp = info.kind == rig::DeviceKind::AmpHead;
        QLinearGradient g(r.topLeft(), r.bottomLeft());
        g.setColorAt(0, rgb(0x2a2420));
        g.setColorAt(1, rgb(0x191512));
        p.setPen(rgb(0x4b3d30));
        p.setBrush(g);
        p.drawRoundedRect(r, 9, 9);
        const QRectF cloth = amp ? QRectF(r.left() + 9, r.top() + 82, r.width() - 18, r.height() - 91)
                                 : QRectF(r.left() + 8, r.top() + 60, r.width() - 16, r.height() - 68);
        p.setBrush(rgb(0x231c16));
        p.drawRoundedRect(cloth, 5, 5);
        p.save();
        QPainterPath clip;
        clip.addRoundedRect(cloth, 5, 5);
        p.setClipPath(clip);
        p.setPen(QPen(rgb(0x3a2f25), 1.4));
        for (double x = cloth.left() - cloth.height(); x < cloth.right(); x += 5)
            p.drawLine(QPointF(x, cloth.bottom()), QPointF(x + cloth.height(), cloth.top()));
        p.restore();
        const QColor ink = rgb(0x2b2118);
        if (amp) {
            const QRectF plate(r.left() + 9, r.top() + 9, r.width() - 18, 66);
            QLinearGradient pg(plate.topLeft(), plate.bottomLeft());
            pg.setColorAt(0, on ? rgb(0xe9dcc4) : rgb(0x9a917f));
            pg.setColorAt(1, on ? rgb(0xcbb994) : rgb(0x857a62));
            p.setPen(Qt::NoPen);
            p.setBrush(pg);
            p.drawRoundedRect(plate, 6, 6);
            p.setPen(ink);
            QFont brand = t.ui(13, QFont::ExtraBold);
            brand.setItalic(true);
            p.setFont(brand);
            p.drawText(QRectF(plate.left() + 10, plate.top() + 4, 190, 18), Qt::AlignVCenter, qv(info.name));
            p.setFont(t.ui(8, QFont::Bold));
            p.drawText(QRectF(plate.right() - 150, plate.top() + 4, 122, 18), Qt::AlignRight | Qt::AlignVCenter, qv(info.category).toUpper());
            const double cell = (plate.width() - 12) / static_cast<double>(std::max<std::size_t>(1, n));
            for (std::size_t i = 0; i < n; ++i) {
                const double cx = plate.left() + 6 + cell * (static_cast<double>(i) + 0.5);
                control(i, QRectF(cx - 12, plate.top() + 25, 24, 24), ink, rgb(0x1d1712), withAlpha(ink, 0.22));
                p.setPen(ink);
                p.setFont(t.ui(7.5, QFont::Bold));
                p.drawText(QRectF(cx - cell / 2, plate.top() + 51, cell, 11), Qt::AlignCenter, qv(info.params[i].name).toUpper());
            }
        } else {
            for (std::size_t i = 0; i < n; ++i) {
                const double cell = (r.width() - 10) / static_cast<double>(n), cx = r.left() + 5 + cell * (static_cast<double>(i) + 0.5);
                control(i, QRectF(cx - 11, r.top() + 24, 22, 22), rgb(0xe9dcc4), rgb(0x1d1712), rgb(0x4b3d30));
                p.setPen(rgb(0xcbb994));
                p.setFont(t.ui(7.5, QFont::Bold));
                p.drawText(QRectF(cx - cell / 2, r.top() + 47, cell, 11), Qt::AlignCenter,
                           p.fontMetrics().elidedText(qv(info.params[i].name).toUpper(), Qt::ElideRight, static_cast<int>(cell)));
            }
            p.setFont(t.ui(9.5, QFont::Bold));
            p.setPen(rgb(0xe9dcc4));
            p.drawText(QRectF(r.left() + 8, r.top() + 6, r.width() - 28, 14), Qt::AlignVCenter,
                       p.fontMetrics().elidedText(qv(info.name), Qt::ElideRight, static_cast<int>(r.width()) - 28));
        }
        const QPointF jewel(r.right() - (amp ? 22 : 13), r.top() + (amp ? 22 : 13));
        lamp(jewel, rgb(0xff5f3d));
        auto& sw = zone(QRectF(jewel.x() - 10, jewel.y() - 10, 20, 20), on ? "On: click to bypass" : "Bypassed: click to turn on");
        sw.cursor = Qt::PointingHandCursor;
        sw.press = [toggle](const QMouseEvent&) { toggle(); };
    }
    p.restore();
}

void RigView::drawPlugin(QPainter& p, int slot, const QRectF& r)
{
    const auto& t = theme();
    const int insert = s_.insert();
    const auto k = static_cast<std::size_t>(slot);
    const auto& ps = s_.project().mixer[static_cast<std::size_t>(insert)].plugins[k];
    const auto running = s_.plugin(ps.id);
    const bool ok = running && running->state() == plugins::SandboxState::Running;
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, t.bg3);
    g.setColorAt(1, t.bg1);
    p.setPen(QPen(ok ? t.line2 : rgb(0xff5f6d), 1));
    p.setBrush(g);
    p.drawRoundedRect(r, 9, 9);
    auto& body = zone(r, qs(ps.name));
    body.menu = [this, insert, k](QPoint at) {
        QMenu m(this);
        m.addAction("Controls…", this, [this, k] { openPluginControls(static_cast<int>(k)); });
        m.addAction("Remove", this, [this, insert, k] {
            s_.editInsert(insert, "Remove plugin", [k](core::MixerInsert& x) { x.plugins.erase(x.plugins.begin() + static_cast<std::ptrdiff_t>(k)); });
        });
        m.exec(at);
    };
    p.setPen(t.text);
    p.setFont(t.ui(11, QFont::DemiBold));
    p.drawText(r.adjusted(10, 8, -10, -72), Qt::TextWordWrap, qs(ps.name));
    p.setPen(ok ? t.mute : rgb(0xff8b95));
    p.setFont(t.ui(9.5));
    p.drawText(QRectF(r.left() + 10, r.top() + 56, r.width() - 20, 14), Qt::AlignVCenter,
               ok ? QString(ps.key.starts_with("vst3:") ? "VST3 plugin" : ps.key.starts_with("clap:") ? "CLAP plugin" : "LV2 plugin") : running ? QString("Plugin crashed") : QString("Not loaded"));
    p.setFont(t.ui(10.5));
    if (ok)
        button(p, QRectF(r.left() + 10, r.bottom() - 54, r.width() - 20, 20), "Controls", false, [this, slot] { openPluginControls(slot); }, {}, ButtonLook::Chip);
    else if (running)
        button(p, QRectF(r.left() + 10, r.bottom() - 54, r.width() - 20, 20), "Restart", false, [this, running] {
            std::string error;
            if (!running->restart(error))
                Q_EMIT s_.message("Could not restart the plugin: " + qs(error));
            update();
        }, {}, ButtonLook::Chip);
    button(p, QRectF(r.left() + 10, r.bottom() - 28, r.width() - 20, 20), ps.bypassed ? "Bypassed" : "On", !ps.bypassed, [this, insert, k] {
        s_.editInsert(insert, "Switch plugin", [k](core::MixerInsert& x) { x.plugins[k].bypassed = !x.plugins[k].bypassed; });
    }, {}, ButtonLook::Chip);
}

/// The strip on top: play a guitar through this chain, and what a MIDI keyboard plays.
void RigView::drawLive(QPainter& p)
{
    const auto& t = theme();
    const int insert = s_.insert(), live = s_.liveInsert();
    const bool on = live == insert;
    const double w = width();
    p.fillRect(QRectF(0, 0, w, kLiveH), on ? withAlpha(t.accent, 0.10) : t.bg0);
    p.setPen(t.line);
    p.drawLine(QPointF(0, kLiveH), QPointF(w, kLiveH));

    p.setFont(t.ui(10.5, QFont::DemiBold));
    button(p, QRectF(10, 7, 72, 20), on ? "Live on" : "Play live", on, [this, insert, on] { s_.setLiveInsert(on ? -1 : insert); },
           live >= 0 && !on ? QString("The input plays through %1 now. Click to move it here.").arg(qs(s_.project().mixer[static_cast<std::size_t>(live)].name))
                            : QString("Play a guitar, bass or microphone through these effects"),
           ButtonLook::Chip);
    const auto config = s_.audio().wantedConfig();
    const auto source = config.inputChannels.empty() ? QString("Choose input") : QString("Input %1").arg(config.inputChannels.front() + 1);
    button(p, QRectF(88, 7, 88, 20), source + " ▾", false, [this] {
        // Queued, so the click is over before the menu's own event loop starts.
        QMetaObject::invokeMethod(this, [this] { inputMenu(mapToGlobal(QPoint(88, 29))); }, Qt::QueuedConnection);
    }, "Choose which sound card input to play", ButtonLook::Chip);
    auto& input = s_.node().liveInput;
    knob(p, QRectF(182, 5, 24, 24), {"Input gain", static_cast<double>(input.gainDb()), -24, 24, 0,
                                     [this](double v) {
                                         s_.node().liveInput.setGainDb(static_cast<float>(v));
                                         update();
                                     },
                                     [](double v) { return QString("%1 dB").arg(v, 0, 'f', 1); }, {}},
         t.accent, true);
    meter_ = QRectF(214, 13, std::clamp(w - 224, 0.0, 180.0), 8);
    p.setPen(Qt::NoPen);
    p.setBrush(t.bg3);
    p.drawRoundedRect(meter_, 3, 3);

    p.setPen(t.mute);
    p.setFont(t.ui(10));
    const auto keys = s_.midiName().isEmpty() ? QString("Computer keys play ") : s_.midiName() + " plays ";
    const auto line = keys + (s_.channel() ? qs(s_.channel()->name) : QString("nothing: add a channel"));
    p.drawText(QRectF(12, 33, w - 24, 18), Qt::AlignVCenter, p.fontMetrics().elidedText(line, Qt::ElideMiddle, static_cast<int>(w) - 24));
    zone(QRectF(10, 33, w - 20, 18), "Notes play the channel selected in the rack, plugin instruments included");
}

void RigView::paintOverlay(QPainter& p)
{
    if (level_ <= 0.0f || meter_.width() <= 0)
        return;
    const double db = 20.0 * std::log10(static_cast<double>(level_));
    p.setPen(Qt::NoPen);
    p.setBrush(level_ >= 0.98f ? rgb(0xff5f6d) : theme().accent);
    p.drawRoundedRect(QRectF(meter_.topLeft(), QSizeF(meter_.width() * std::clamp((db + 60) / 60, 0.0, 1.0), meter_.height())), 3, 3);
}

void RigView::inputMenu(QPoint at)
{
    const auto config = s_.audio().wantedConfig();
    QMenu m(this);
    const auto choices = rig::listInputChoices(s_.audio(), config.backend);
    for (const auto& c : choices) {
        auto* a = m.addAction(qs(c.label) + (c.isDefault ? "  (default)" : ""), this, [this, c] { s_.pickInput(c); });
        a->setCheckable(true);
        a->setChecked(!config.inputChannels.empty() && config.inputChannels.front() == c.channel && config.inputDevice == c.deviceId);
    }
    if (choices.empty())
        m.addAction("No inputs found. Is the sound card plugged in?")->setEnabled(false);
    m.addSeparator();
    const auto mode = s_.node().liveInput.mode();
    for (const auto& [name, value] : {std::pair{"One input, both sides (guitar)", rig::InputMode::Mono},
                                      std::pair{"Two inputs mixed together", rig::InputMode::MonoSum}, std::pair{"Two inputs in stereo", rig::InputMode::Stereo}}) {
        auto* a = m.addAction(name, this, [this, value = value] {
            if (value != rig::InputMode::Mono)
                s_.needInputs();
            s_.node().liveInput.setMode(value);
        });
        a->setCheckable(true);
        a->setChecked(mode == value);
    }
    m.exec(at);
}

void RigView::paint(QPainter& p)
{
    const auto& t = theme();
    drawLive(p);
    const auto devices = s_.node().rig(s_.insert()).size();
    if (boxes_.size() != devices + pluginCount())
        (void)layout(width(), boxes_);
    if (boxes_.empty()) {
        p.setPen(t.mute);
        p.drawText(rect().adjusted(20, static_cast<int>(kLiveH), -20, 0), Qt::AlignCenter | Qt::TextWordWrap,
                   "No effects on this insert. Add pedals, an amp or a plugin with + Add effect.");
        return;
    }
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        const auto& r = boxes_[i];
        if (i > 0 && boxes_[i - 1].top() == r.top()) {
            p.setPen(QPen(t.dim, 1.5, Qt::SolidLine, Qt::RoundCap));
            const double x = r.left() - kGap / 2, y = r.center().y();
            p.drawPolyline(QPolygonF{{x - 2, y - 4}, {x + 2, y}, {x - 2, y + 4}});
        }
        if (i < devices)
            drawDevice(p, static_cast<int>(i), r);
        else
            drawPlugin(p, static_cast<int>(i - devices), r);
    }
}

void RigView::deviceMenu(int slot, QPoint at)
{
    const int insert = s_.insert();
    const auto k = static_cast<std::size_t>(slot);
    QMenu m(this);
    m.addAction("Reset knobs", this, [this, insert, k] { s_.editRig(insert, "Reset effect", [k](rig::Pedalboard& b) { b.at(k).resetParamsToDefault(); }); });
    m.addAction("Remove", this, [this, insert, k] { s_.editRig(insert, "Remove effect", [k](rig::Pedalboard& b) { b.remove(k); }); });
    m.exec(at);
}

void RigView::addMenu(QPoint at)
{
    const int insert = s_.insert();
    QMenu m(this);
    auto* pedals = m.addMenu("Pedals");
    auto* amps = m.addMenu("Amp heads");
    auto* cabs = m.addMenu("Cabinets");
    for (const auto* d : rig::catalog()) {
        auto* into = d->kind == rig::DeviceKind::Pedal ? pedals : d->kind == rig::DeviceKind::AmpHead ? amps : cabs;
        into->addAction(QString("%1  (%2)").arg(qv(d->name), qv(d->category)), this, [this, insert, d] {
            s_.editRig(insert, "Add " + qv(d->name), [d](rig::Pedalboard& b) { b.insert(rig::createDevice(d->id)); });
        });
    }
    auto* plug = m.addMenu("Plugins");
    plugins::BrowserQuery q;
    int shown = 0;
    for (const auto* info : s_.registry().search(q)) {
        if (info->kind == plugins::PluginKind::Instrument)
            continue;
        if (++shown > 40) {
            plug->addAction("More in the browser's Plugins tab")->setEnabled(false);
            break;
        }
        plug->addAction(qs(info->name), this, [this, copy = *info] { s_.addPluginEffect(copy); });
    }
    if (shown == 0)
        plug->addAction("No plugin effects found")->setEnabled(false);
    m.exec(at);
}

void RigView::presetMenu(QPoint at)
{
    const int insert = s_.insert();
    QMenu m(this);
    for (const auto& b : rig::builtinPresets())
        if (const auto preset = rig::fromJson(b.json))
            m.addAction(qs(preset->name), this, [this, insert, preset = *preset] {
                s_.editRig(insert, "Load " + qs(preset.name), [&](rig::Pedalboard& board) { (void)rig::apply(preset, board); });
            });
    m.addSeparator();
    m.addAction("Open rig file…", this, [this, insert] {
        const auto path = QFileDialog::getOpenFileName(this, "Open rig", {}, "FreeStudio rigs (*.json)");
        QFile f(path);
        if (path.isEmpty() || !f.open(QIODevice::ReadOnly))
            return;
        std::string error;
        if (const auto preset = rig::fromJson(f.readAll().toStdString(), &error))
            s_.editRig(insert, "Load rig", [&](rig::Pedalboard& board) { (void)rig::apply(*preset, board); });
        else
            Q_EMIT s_.message("Not a rig file: " + qs(error));
    });
    m.addAction("Save rig as…", this, [this, insert] {
        auto path = QFileDialog::getSaveFileName(this, "Save rig", "my-rig.json", "FreeStudio rigs (*.json)");
        if (path.isEmpty())
            return;
        QFile f(path);
        const auto json = rig::toJson(rig::capture(s_.node().rig(insert), "My rig"));
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(QByteArray::fromStdString(json)) < 0)
            Q_EMIT s_.message("Could not write " + path);
    });
    m.addAction("Remove all effects", this, [this, insert] { s_.editRig(insert, "Clear effects", [](rig::Pedalboard& b) { b.clear(); }); });
    m.exec(at);
}

void RigView::openPluginControls(int slot)
{
    const auto& ps = s_.project().mixer[static_cast<std::size_t>(s_.insert())].plugins[static_cast<std::size_t>(slot)];
    const auto plugin = s_.plugin(ps.id);
    if (!plugin)
        return;
    std::string error;
    const auto params = plugin->parameters(error);
    auto* d = new QDialog(window());
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(qs(ps.name));
    d->resize(420, std::min(520, 90 + static_cast<int>(params.size()) * 34));
    auto* outer = new QVBoxLayout(d);
    auto* area = new QScrollArea;
    area->setWidgetResizable(true);
    auto* inner = new QWidget;
    auto* form = new QFormLayout(inner);
    if (params.empty())
        form->addRow(new QLabel(error.empty() ? "This plugin has no controls." : qs(error)));
    for (const auto& prm : params) {
        auto* row = new QWidget;
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(0, 0, 0, 0);
        auto* slider = new QSlider(Qt::Horizontal);
        auto* value = new QLabel;
        value->setFixedWidth(70);
        const double lo = prm.minValue, hi = prm.maxValue > prm.minValue ? prm.maxValue : prm.minValue + 1;
        const int steps = prm.stepped ? std::clamp(static_cast<int>(hi - lo), 1, 10000) : 1000;
        slider->setRange(0, steps);
        const double now = plugin->parameterValue(prm.id).value_or(prm.defaultValue);
        slider->setValue(static_cast<int>(std::lround((now - lo) / (hi - lo) * steps)));
        value->setText(QString::number(now, 'g', 4));
        connect(slider, &QSlider::valueChanged, d, [=, id = prm.id](int v) {
            const double x = lo + (hi - lo) * v / steps;
            plugin->setParameter(id, x);
            value->setText(QString::number(x, 'g', 4));
        });
        line->addWidget(slider, 1);
        line->addWidget(value);
        form->addRow(qs(prm.name), row);
    }
    area->setWidget(inner);
    outer->addWidget(area);
    d->show();
}

} // namespace freestudio::app
