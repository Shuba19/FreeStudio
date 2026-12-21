#include "ChannelRack.hpp"

#include "PluginDialog.hpp"

#include "Panel.hpp"
#include "freestudio/studio/Templates.hpp"

#include <QColorDialog>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace freestudio::app {

namespace {
constexpr double kRow = 37, kTop = 8, kStepsX = 222;

bool acceptable(const QMimeData* m)
{
    return m->hasFormat(kSampleMime) || m->hasFormat(kPluginMime) || m->hasUrls();
}

QString faderText(double v)
{
    const auto db = static_cast<double>(core::faderDb(static_cast<float>(v)));
    return v <= 0.001 ? QString("off") : QString("%1%2 dB").arg(db >= 0 ? "+" : "").arg(db, 0, 'f', 1);
}
QString panText(double v)
{
    const int n = static_cast<int>(std::lround(v * 100));
    return n == 0 ? QString("centre") : QString("%1% %2").arg(std::abs(n)).arg(n < 0 ? "left" : "right");
}
} // namespace

ChannelRack::ChannelRack(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    setAcceptDrops(true);
    connect(&s_, &Studio::projectChanged, this, [this] {
        setMinimumHeight(sizeHint().height());
        update();
    });
    connect(&s_, &Studio::selectionChanged, this, &Surface::update);
    setCached(true);
    connect(&s_, &Studio::tick, this, &ChannelRack::refresh);
    setMinimumHeight(sizeHint().height());
}

QSize ChannelRack::sizeHint() const
{
    return {640, static_cast<int>(kTop * 2 + kRow * static_cast<double>(s_.project().channels.size()) + 26)};
}

QRectF ChannelRack::lightRect(int row) const { return {12, kTop + row * kRow + (kRow - 7) / 2 - 5, 10, 10}; }

void ChannelRack::paintOverlay(QPainter& p)
{
    const auto& t = theme();
    const auto& channels = s_.project().channels;
    p.setPen(Qt::NoPen);
    for (std::size_t i = 0; i < std::min(channels.size(), flash_.size()); ++i) {
        const auto flash = static_cast<double>(flash_[i]);
        if (flash <= 0 || channels[i].muted)
            continue;
        const auto led = lightRect(static_cast<int>(i));
        p.setBrush(withAlpha(t.accent, 0.4 * flash));
        p.drawEllipse(led.adjusted(-4, -4, 4, 4));
        p.setBrush(mix(mix(t.accent, t.bg2, 0.35), mix(t.accent, Qt::white, 0.4), flash));
        p.drawEllipse(led);
    }
}

void ChannelRack::refresh()
{
    // The whole rack repaints when the playing step moves, the lights alone in between.
    bool dirty = false;
    for (std::size_t i = 0; i < std::min(s_.project().channels.size(), seen_.size()); ++i) {
        const auto h = s_.node().hits(static_cast<int>(i));
        if (h != seen_[i]) {
            seen_[i] = h;
            flash_[i] = 1.0f;
            dirty = true;
        } else if (flash_[i] > 0.02f) {
            flash_[i] *= 0.68f;
            dirty = true;
        } else {
            flash_[i] = 0.0f;
        }
    }
    const double pos = s_.patternPosition();
    const int step = pos < 0 ? -1 : static_cast<int>(pos / core::kStepTicks);
    if (step != lastStep_) {
        lastStep_ = step;
        update();
    } else if (dirty) {
        updateOverlay();
    }
}

void ChannelRack::setStep(int index, int step, bool on)
{
    const auto& c = s_.project().channels[static_cast<std::size_t>(index)];
    const auto start = step * core::kStepTicks, end = start + core::kStepTicks;
    s_.editPattern(on ? "Paint steps" : "Erase steps", [&](core::Pattern& p) {
        auto& notes = p.laneFor(c.id).notes;
        const auto inside = [&](const core::Note& n) { return n.start >= start && n.start < end; };
        const bool has = std::any_of(notes.begin(), notes.end(), inside);
        if (on && !has)
            notes.push_back({start, core::kStepTicks, studio::defaultKey(c), 0.8f, false});
        else if (!on)
            std::erase_if(notes, inside);
    }, "steps");
}

void ChannelRack::paintSteps(QPainter& p, int index, const QRectF& area, int playStep)
{
    const auto& t = theme();
    const auto& c = s_.project().channels[static_cast<std::size_t>(index)];
    const auto& pat = s_.pattern();
    const auto* lane = pat.lane(c.id);
    const QColor color = rgb(c.color);

    if (c.pianoRoll) {
        p.setPen(t.line);
        p.setBrush(t.bg0);
        p.drawRoundedRect(area.adjusted(0.5, 1.5, -0.5, -1.5), 6, 6);
        if (lane && !lane->notes.empty()) {
            const auto [lo, hi] = std::minmax_element(lane->notes.begin(), lane->notes.end(),
                                                      [](const auto& a, const auto& b) { return a.key < b.key; });
            const double span = std::max(6, hi->key - lo->key), w = (area.width() - 8) / static_cast<double>(pat.length);
            const double low = lo->key;
            p.setPen(Qt::NoPen);
            for (const auto& n : lane->notes) {
                p.setBrush(withAlpha(color, 0.4 + 0.6 * static_cast<double>(n.velocity)));
                const double y = area.bottom() - 6 - (n.key - low) / span * (area.height() - 13);
                p.drawRoundedRect(QRectF(area.left() + 4 + static_cast<double>(n.start) * w, y - 1.5,
                                         std::max(2.0, static_cast<double>(n.length) * w - 1), 3), 1.5, 1.5);
            }
        } else {
            p.setPen(t.dim);
            p.drawText(area, Qt::AlignCenter, "Click to open the piano roll");
        }
        if (s_.patternPosition() >= 0) {
            const double x = area.left() + 4 + s_.patternPosition() / static_cast<double>(pat.length) * (area.width() - 8);
            p.fillRect(QRectF(x, area.top() + 3, 1.5, area.height() - 6), t.accent);
        }
        auto& z = zone(area, "Open in the piano roll");
        z.cursor = Qt::PointingHandCursor;
        z.press = [this, index](const QMouseEvent&) {
            s_.selectChannel(index);
            Q_EMIT openPianoRoll();
        };
        return;
    }

    const int steps = static_cast<int>(pat.length / core::kStepTicks);
    const double gapGroup = steps > 32 ? 2 : 7, gap = steps > 32 ? 1 : 3;
    const double groups = std::ceil(steps / 4.0);
    const double w = std::clamp((area.width() - (groups - 1) * gapGroup - (steps - groups) * gap) / steps, 3.0, 60.0);
    const auto stepRect = [=](int i) {
        const int g = i / 4;
        return QRectF(area.left() + i * (w + gap) + g * (gapGroup - gap), area.top(), w, area.height());
    };
    std::vector<float> velocity(static_cast<std::size_t>(steps), -1.0f);
    if (lane)
        for (const auto& n : lane->notes)
            if (const auto i = static_cast<std::size_t>(n.start / core::kStepTicks); i < velocity.size())
                velocity[i] = std::max(velocity[i], n.velocity);
    const double r = std::min(5.0, w / 3);
    for (int i = 0; i < steps; ++i) {
        const QRectF b = stepRect(i).adjusted(0.5, 1.5, -0.5, -1.5);
        const float v = velocity[static_cast<std::size_t>(i)];
        const bool now = i == playStep;
        if (v >= 0) {
            const double a = 0.4 + 0.6 * static_cast<double>(v);
            if (now) {
                p.setPen(QPen(withAlpha(color, 0.35), 4));
                p.drawRoundedRect(b, r, r);
            }
            p.setPen(now ? QPen(t.text, 1.2) : QPen(withAlpha(color, a), 1));
            p.setBrush(mix(t.step, now ? mix(color, Qt::white, 0.3) : color, a));
            p.drawRoundedRect(b, r, r);
            p.setPen(Qt::NoPen);
            p.setBrush(withAlpha(Qt::black, 0.22));
            p.drawRoundedRect(QRectF(b.left(), b.bottom() - 3, b.width(), 3), 1.5, 1.5);
        } else {
            p.setPen(QPen(now ? t.accent : t.stepLine, now ? 1.3 : 1));
            p.setBrush((i / 4) % 2 ? t.step : mix(t.step, t.text, 0.055));
            p.drawRoundedRect(b, r, r);
        }
    }
    // One zone for the row, so a drag paints across steps.
    auto& z = zone(area, "Click to toggle, drag to paint, right-click to clear. Wheel over a step sets its velocity.");
    const auto stepAt = [=](double x) {
        for (int i = 0; i < steps; ++i)
            if (x < stepRect(i).right() + gap / 2 || i + 1 == steps)
                return i;
        return steps - 1;
    };
    auto state = std::make_shared<int>(0);   // 1 = painting, 0 = erasing
    const auto has = velocity;
    z.press = [=, this](const QMouseEvent& e) {
        const int i = stepAt(e.position().x());
        *state = e.button() == Qt::LeftButton && has[static_cast<std::size_t>(i)] < 0;
        setStep(index, i, *state != 0);
        s_.selectChannel(index);
    };
    z.move = [=, this](const QMouseEvent& e) {
        if (e.position().x() >= area.left() && e.position().x() <= stepRect(steps - 1).right())
            setStep(index, stepAt(e.position().x()), *state != 0);
    };
    const auto id = c.id;
    z.wheel = [=, this](int n) {
        const int i = stepAt(mouse().x());
        s_.editPattern("Step velocity", [&](core::Pattern& q) {
            for (auto& note : q.laneFor(id).notes)
                if (note.start / core::kStepTicks == i)
                    note.velocity = std::clamp(note.velocity + 0.06f * static_cast<float>(n), 0.05f, 1.0f);
        }, "velocity");
    };
}

void ChannelRack::paint(QPainter& p)
{
    const auto& t = theme();
    const auto& project = s_.project();
    const double playing = s_.patternPosition();
    const int playStep = playing < 0 ? -1 : static_cast<int>(playing / core::kStepTicks);

    for (int i = 0; i < static_cast<int>(project.channels.size()); ++i) {
        const auto& c = project.channels[static_cast<std::size_t>(i)];
        const auto id = qs(c.id);
        const QColor color = rgb(c.color);
        const double y = kTop + i * kRow, h = kRow - 7;
        if (dropRow_ == i) {
            p.setPen(QPen(t.accent, 1, Qt::DashLine));
            p.setBrush(withAlpha(t.accent, 0.08));
            p.drawRoundedRect(QRectF(4, y - 3, width() - 8, kRow), 6, 6);
        }
        p.setOpacity(c.muted ? 0.5 : 1.0);

        // Mute light
        const QRectF led = lightRect(i);
        p.setPen(Qt::NoPen);
        p.setBrush(c.muted ? t.line2 : mix(t.accent, t.bg2, 0.35));
        p.drawEllipse(led);
        auto& mute = zone(led.adjusted(-5, -7, 5, 7), c.muted ? "Turn on (right-click: solo)" : "Mute (right-click: solo)");
        mute.cursor = Qt::PointingHandCursor;
        mute.press = [this, i](const QMouseEvent&) {
            s_.editChannel(i, "Mute channel", [](core::Channel& x) { x.muted = !x.muted; });
        };
        mute.menu = [this, i](QPoint) {
            s_.edit("Solo channel", [&](core::Project& q) {
                bool alone = !q.channels[static_cast<std::size_t>(i)].muted;
                for (std::size_t k = 0; k < q.channels.size(); ++k)
                    alone = alone && (static_cast<int>(k) == i || q.channels[k].muted);
                for (std::size_t k = 0; k < q.channels.size(); ++k)
                    q.channels[k].muted = !alone && static_cast<int>(k) != i;
            });
        };

        const auto key = "ch" + id;
        knob(p, QRectF(31, y + h / 2 - 10.5, 21, 21),
             {"Pan", static_cast<double>(c.pan), -1, 1, 0,
              [this, i, key](double v) { s_.editChannel(i, "Pan", [v](core::Channel& x) { x.pan = static_cast<float>(std::abs(v) < 0.03 ? 0 : v); }, key + "pan"); },
              panText, "channel/" + id + "/pan"}, t.mute, true);
        knob(p, QRectF(58, y + h / 2 - 10.5, 21, 21),
             {"Volume", static_cast<double>(c.volume), 0, 1, 0.8,
              [this, i, key](double v) { s_.editChannel(i, "Volume", [v](core::Channel& x) { x.volume = static_cast<float>(v); }, key + "vol"); },
              faderText, "channel/" + id + "/volume"}, color);

        // Name
        const QRectF name(87, y + 1, 104, h - 2);
        const bool selected = i == s_.channelIndex();
        p.setPen(QPen(selected ? t.accent : t.line2, 1));
        p.setBrush(selected ? mix(t.bg3, t.accent, 0.1) : t.bg3);
        p.drawRoundedRect(name.adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRoundedRect(QRectF(name.left() + 8, name.center().y() - 7, 4, 14), 2, 2);
        p.setFont(t.ui(11.5, QFont::DemiBold));
        p.setPen(t.text);
        p.drawText(name.adjusted(18, 0, -4, 0), Qt::AlignVCenter,
                   p.fontMetrics().elidedText(qs(c.name), Qt::ElideRight, static_cast<int>(name.width()) - 22));
        auto& nz = zone(name, qs(c.name) + ": click to play, double-click for the piano roll, right-click for more");
        nz.cursor = Qt::PointingHandCursor;
        const int note = studio::defaultKey(c);
        nz.press = [this, i, note](const QMouseEvent&) {
            s_.selectChannel(i);
            s_.node().noteOn(i, note, 0.8f);
        };
        nz.release = [this, i, note](const QMouseEvent&) { s_.node().noteOff(i, note); };
        nz.doubleClick = [this, i](const QMouseEvent&) {
            s_.selectChannel(i);
            Q_EMIT openPianoRoll();
        };
        nz.menu = [this, i](QPoint at) { rowMenu(i, at); };

        // Mixer insert
        const QRectF ins(194, y, 24, h);
        p.setFont(t.digits(10.5));
        p.setPen(t.mute);
        p.drawText(ins, Qt::AlignCenter, c.insert == 0 ? QString("M") : QString::number(c.insert));
        Param route{"Mixer insert", static_cast<double>(c.insert), 0, static_cast<double>(project.mixer.size()) - 1, 1,
                    [this, i, key](double v) { s_.editChannel(i, "Route channel", [v](core::Channel& x) { x.insert = static_cast<int>(std::lround(v)); }, key + "ins"); },
                    [this](double v) { return qs(s_.project().mixer[static_cast<std::size_t>(std::lround(v))].name); }, {}};
        route.step = 1;
        param(ins, route);

        p.setFont(t.ui(10.5));
        paintSteps(p, i, QRectF(kStepsX, y, width() - kStepsX - 12, h), playStep);
        p.setOpacity(1.0);
    }

    if (dropRow_ == -1) {
        const double y = kTop + static_cast<double>(project.channels.size()) * kRow;
        p.setPen(QPen(t.accent, 1, Qt::DashLine));
        p.setBrush(withAlpha(t.accent, 0.08));
        p.drawRoundedRect(QRectF(8, y, width() - 16, 24), 6, 6);
        p.drawText(QRectF(8, y, width() - 16, 24), Qt::AlignCenter, "Drop to add a channel");
    } else if (project.channels.empty()) {
        p.setPen(t.mute);
        p.drawText(rect(), Qt::AlignCenter, "Double-click a sound in the browser, or use + Add channel.");
    }
}

void ChannelRack::backgroundPress(QMouseEvent&) {}

void ChannelRack::rowMenu(int index, QPoint at)
{
    s_.selectChannel(index);
    const auto c = s_.project().channels[static_cast<std::size_t>(index)];
    const auto fill = [this, c](int every) {
        s_.editPattern("Fill steps", [&](core::Pattern& p) {
            auto& notes = p.laneFor(c.id).notes;
            notes.clear();
            for (core::Ticks at2 = 0; at2 < p.length; at2 += every * core::kStepTicks)
                notes.push_back({at2, core::kStepTicks, studio::defaultKey(c), 0.8f, false});
        });
    };
    QMenu m(this);
    if (!c.deviceUri.starts_with("freestudio:"))
        m.addAction("Plugin controls…", this, [this, c] { showPluginControls(s_, c.id, qs(c.name), window()); });
    m.addAction("Rename…", this, [this, index, c] {
        bool ok = false;
        const auto name = QInputDialog::getText(this, "Rename channel", "Name", QLineEdit::Normal, qs(c.name), &ok).trimmed();
        if (ok && !name.isEmpty())
            s_.editChannel(index, "Rename channel", [&](core::Channel& x) { x.name = name.toStdString(); });
    });
    m.addAction("Colour…", this, [this, index, c] {
        const auto color = QColorDialog::getColor(rgb(c.color), this, "Channel colour");
        if (color.isValid())
            s_.editChannel(index, "Colour channel", [&](core::Channel& x) { x.color = color.rgb() & 0xFFFFFFu; });
    });
    m.addAction("Load a WAV file…", this, [this, index] {
        const auto f = QFileDialog::getOpenFileName(this, "Load sample", {}, "WAV files (*.wav *.WAV)");
        if (!f.isEmpty())
            s_.replaceSample(index, f.toStdString());
    });
    m.addSeparator();
    m.addAction(c.pianoRoll ? "Show as steps" : "Show as piano roll", this, [this, index] {
        s_.editChannel(index, "Change channel view", [](core::Channel& x) { x.pianoRoll = !x.pianoRoll; });
    });
    auto* f = m.addMenu("Fill");
    f->addAction("Every step", this, [fill] { fill(1); });
    f->addAction("Every 2 steps", this, [fill] { fill(2); });
    f->addAction("Every 4 steps", this, [fill] { fill(4); });
    f->addAction("Every 8 steps", this, [fill] { fill(8); });
    m.addAction("Clear notes", this, [this, c] {
        s_.editPattern("Clear notes", [&](core::Pattern& p) { p.laneFor(c.id).notes.clear(); });
    });
    m.addSeparator();
    m.addAction("Move up", this, [this, index] { s_.moveChannel(index, index - 1); });
    m.addAction("Move down", this, [this, index] { s_.moveChannel(index, index + 1); });
    m.addAction("Duplicate", this, [this, index] { s_.duplicateChannel(index); });
    m.addAction("Delete", this, [this, index] { s_.removeChannel(index); });
    m.exec(at);
}

int ChannelRack::rowAt(double y) const
{
    const int row = static_cast<int>((y - kTop) / kRow);
    return row >= 0 && row < static_cast<int>(s_.project().channels.size()) ? row : -1;
}

void ChannelRack::dragEnterEvent(QDragEnterEvent* e)
{
    if (acceptable(e->mimeData()))
        e->acceptProposedAction();
}

void ChannelRack::dragMoveEvent(QDragMoveEvent* e)
{
    dropRow_ = e->mimeData()->hasFormat(kPluginMime) ? -1 : rowAt(e->position().y());
    update();
    e->acceptProposedAction();
}

void ChannelRack::dragLeaveEvent(QDragLeaveEvent*)
{
    dropRow_ = -2;
    update();
}

void ChannelRack::dropEvent(QDropEvent* e)
{
    int row = rowAt(e->position().y());
    dropRow_ = -2;
    const auto* m = e->mimeData();
    if (m->hasFormat(kPluginMime)) {
        if (const auto* info = s_.registry().find(m->data(kPluginMime).toStdString())) {
            if (info->kind == plugins::PluginKind::Effect)
                s_.addPluginEffect(*info);
            else
                s_.addPluginChannel(*info);
        }
    } else {
        std::vector<std::string> sources;
        if (m->hasFormat(kSampleMime))
            sources.push_back(m->data(kSampleMime).toStdString());
        else
            for (const auto& u : m->urls())
                if (u.isLocalFile())
                    sources.push_back(u.toLocalFile().toStdString());
        for (const auto& src : sources) {
            if (src.starts_with("freestudio:"))
                s_.addSynth(src);
            else if (row >= 0)
                s_.replaceSample(row, src);
            else
                s_.addSampler(src);
            row = -1;   // several files: the first replaces, the rest are added
        }
    }
    e->acceptProposedAction();
    update();
}

// ------------------------------------------------------------------ inspector

ChannelInspector::ChannelInspector(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    setFixedHeight(52);
    connect(&s_, &Studio::projectChanged, this, &Surface::update);
    connect(&s_, &Studio::selectionChanged, this, &Surface::update);
}

void ChannelInspector::paint(QPainter& p)
{
    const auto& t = theme();
    p.setPen(t.line);
    p.drawLine(0, 0, width(), 0);
    const auto* c = s_.channel();
    if (!c)
        return;
    const int i = s_.channelIndex();
    const QColor color = rgb(c->color);
    const auto id = qs(c->id);
    const bool sampler = c->deviceUri == "freestudio:sampler", builtin = c->deviceUri.starts_with("freestudio:");

    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(12, 14, 4, 24), 2, 2);
    p.setPen(t.text);
    p.setFont(t.ui(12, QFont::DemiBold));
    p.drawText(QRectF(24, 9, 130, 17), Qt::AlignVCenter, p.fontMetrics().elidedText(qs(c->name), Qt::ElideRight, 126));
    p.setPen(t.mute);
    p.setFont(t.ui(10.5));
    p.drawText(QRectF(24, 26, 130, 15), Qt::AlignVCenter,
               sampler ? "Sampler" : c->deviceUri == "freestudio:808" ? "808 bass" : c->deviceUri == "freestudio:pluck" ? "Pluck synth" : "Plugin");

    double x = 164;
    const auto dial = [&](const QString& label, const QString& target, double value, double min, double max, double fallback,
                          float core::Channel::*field, std::function<QString(double)> text, double step = 0) {
        Param v{label, value, min, max, fallback,
                [this, i, label, field](double n) {
                    s_.editChannel(i, label, [&](core::Channel& ch) { ch.*field = static_cast<float>(field == &core::Channel::pitch ? std::round(n) : n); },
                                   "insp" + label);
                }, std::move(text), "channel/" + id + "/" + target};
        v.step = step;
        knob(p, QRectF(x + 9, 5, 26, 26), v, color, min < 0);
        p.setPen(t.mute);
        p.setFont(t.ui(9.5));
        p.drawText(QRectF(x, 33, 44, 13), Qt::AlignCenter, label);
        x += 48;
    };
    const auto percent = [](double v) { return QString("%1%").arg(std::lround(v * 100)); };
    dial("Pitch", "pitch", static_cast<double>(c->pitch), -24, 24, 0, &core::Channel::pitch,
         [](double v) { return QString("%1%2 st").arg(v > 0 ? "+" : "").arg(std::lround(v)); }, 1);
    if (builtin && (!sampler || !c->oneShot))
        dial(sampler ? "Release" : "Decay", "decay", static_cast<double>(c->decay), 0, 1, 0.5, &core::Channel::decay, percent);
    if (builtin && !sampler)
        dial(c->deviceUri == "freestudio:808" ? "Drive" : "Bright", "tone", static_cast<double>(c->tone), 0, 1, 0.5, &core::Channel::tone, percent);

    x += 8;
    p.setFont(t.ui(11));
    if (sampler) {
        button(p, QRectF(x, 14, 72, 24), "One-shot", c->oneShot,
               [this, i] { s_.editChannel(i, "One-shot", [](core::Channel& ch) { ch.oneShot = !ch.oneShot; }); },
               "On: always play the whole sound. Off: stop when the note ends.", ButtonLook::Chip);
        x += 80;
    }
    button(p, QRectF(x, 14, 80, 24), c->chokeGroup ? QString("Choke %1").arg(c->chokeGroup) : QString("Choke off"), c->chokeGroup != 0,
           [this, i] { s_.editChannel(i, "Choke group", [](core::Channel& ch) { ch.chokeGroup = (ch.chokeGroup + 1) % 5; }); },
           "Channels in one choke group cut each other off, like a closed hat stopping an open one.", ButtonLook::Chip);
}

} // namespace freestudio::app
