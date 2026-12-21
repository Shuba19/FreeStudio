#include "Playlist.hpp"

#include "Panel.hpp"
#include "PluginDialog.hpp"
#include "StripKnob.hpp"

#include <QButtonGroup>
#include <QColorDialog>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QToolTip>
#include <QUrl>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace freestudio::app {

namespace {
constexpr double kHead = 176, kRuler = 22, kPatternTrack = 42, kTrack = 56, kLane = 50, kLanePad = 7;
struct Snap {
    const char* name;
    core::Ticks ticks;
};
constexpr std::array kSnaps{Snap{"Bar", core::kBarTicks}, Snap{"1/2", core::kBarTicks / 2}, Snap{"Beat", core::kPpq},
                            Snap{"Step", core::kStepTicks}};

/// Audio cuts and fades do not have to sit on the bar.
constexpr core::Ticks kFineGrid = core::kStepTicks;

bool isAudio(const core::Clip& c) { return !c.sample.empty(); }

QString instrumentName(Studio& s, const core::PlaylistTrack& t)
{
    const auto* c = s.project().channel(t.channelId);
    if (!c)
        return "no instrument";
    if (c->deviceUri == "freestudio:808")
        return "808 bass";
    if (c->deviceUri == "freestudio:pluck")
        return "Pluck synth";
    const auto* info = s.registry().find(c->deviceUri);
    return info ? qs(info->name) : QString("Sampler");
}
} // namespace

Playlist::Playlist(Studio& studio, QWidget* parent) : TimeCanvas(parent), s_(studio)
{
    setAcceptDrops(true);
    setMinimumSize(300, 110);
    connect(&s_, &Studio::projectChanged, this, [this] {
        std::erase_if(selected_, [n = static_cast<int>(s_.project().playlist.size())](int i) { return i >= n; });
        layoutRows();
        update();
    });
    connect(&s_, &Studio::automationAdded, this, [this](int insert) {
        folded_.erase(insert);
        layoutRows();
        for (const auto& row : rows_)   // bring the new lane into view
            if (row.insert == insert && row.lane >= 0 && row.y + row.h > scrollY() + laneRect().height()) {
                setExtent(static_cast<double>(s_.project().songLength() + 8 * core::kBarTicks) * tickWidth(), rows_.back().y + rows_.back().h,
                          laneRect().width(), laneRect().height());
                scrollTo(scrollX(), row.y + row.h - laneRect().height());
            }
        update();
    });
    layoutRows();
    connect(&s_, &Studio::selectionChanged, this, &Surface::update);
    connect(&s_, &Studio::transportChanged, this, &Surface::update);
    connect(&s_, &Studio::tick, this, [this] {
        const double x = s_.songMode() ? std::round(xOf(s_.position())) : -1;
        if (x == lastX_)
            return;
        if (s_.playing() && x > width() - 40 && drag_ == Drag::None)   // follow the song
            scrollTo(scrollX() + laneRect().width() * 0.8, scrollY());
        lastX_ = x;
        update();
    });
}

void Playlist::addChips(Panel& panel)
{
    struct Entry {
        const char* name;
        Tool tool;
        const char* tip;
    };
    auto* group = new QButtonGroup(this);
    for (const auto& e : {Entry{"Paint", Tool::Paint, "Click to place the current pattern, drag clips to move them, right-click for more, right-drag to delete"},
                          Entry{"Slice", Tool::Slice, "Click a clip to cut it in two at the snap line"},
                          Entry{"Select", Tool::Select, "Drag a box around clips. Ctrl+D repeats them, Delete removes them"}}) {
        auto* b = panel.addChip(e.name, true);
        b->setToolTip(e.tip);
        b->setChecked(e.tool == tool_);
        group->addButton(b);
        connect(b, &QPushButton::clicked, this, [this, tool = e.tool] { tool_ = tool; });
    }
    auto* snap = panel.addChip("Snap: Bar");
    connect(snap, &QPushButton::clicked, this, [this, snap] {
        QMenu m(this);
        for (const auto& s : kSnaps)
            m.addAction(s.name, this, [this, s, snap] { snap_ = s.ticks; snap->setText(QString("Snap: ") + s.name); });
        m.exec(snap->mapToGlobal(QPoint(0, snap->height() + 2)));
    });
    auto* add = panel.addChip("+ Track");
    connect(add, &QPushButton::clicked, this, [this, add] {
        QMenu m(this);
        addInsertActions(m, -1);
        m.exec(add->mapToGlobal(QPoint(0, add->height() + 2)));
    });
    const auto info = [this, &panel] {
        const auto bars = s_.project().songLength() / core::kBarTicks;
        panel.setSubtitle(QString("%1 bars").arg(bars));
    };
    connect(&s_, &Studio::projectChanged, &panel, info);
    info();
}

double Playlist::xOf(double tick) const { return kHead + tick * tickWidth() - scrollX(); }
double Playlist::tickAt(double x) const { return (x - kHead + scrollX()) / tickWidth(); }
int Playlist::trackAt(double y) const
{
    const auto* row = rowAt(y);
    return row ? row->track : -1;
}
QRectF Playlist::laneRect() const { return {kHead, kRuler, width() - kHead, height() - kRuler}; }

void Playlist::layoutRows()
{
    rows_.clear();
    const auto& p = s_.project();
    double y = 0;
    const auto add = [&](int track, int insert, int lane, double h) {
        rows_.push_back({track, insert, lane, y, h});
        y += h;
    };
    std::set<int> owned;
    for (std::size_t i = 0; i < p.tracks.size(); ++i) {
        const auto& t = p.tracks[i];
        add(static_cast<int>(i), -1, -1, t.kind == core::TrackKind::Pattern ? kPatternTrack : kTrack);
        if (t.insert < 0 || static_cast<std::size_t>(t.insert) >= p.mixer.size() || !owned.insert(t.insert).second || folded_.contains(t.insert))
            continue;
        for (std::size_t l = 0; l < p.mixer[static_cast<std::size_t>(t.insert)].automation.size(); ++l)
            add(static_cast<int>(i), t.insert, static_cast<int>(l), kLane);
    }
    for (std::size_t i = 0; i < p.mixer.size(); ++i)
        if (!owned.contains(static_cast<int>(i)))
            for (std::size_t l = 0; l < p.mixer[i].automation.size(); ++l)
                add(-1, static_cast<int>(i), static_cast<int>(l), kLane);
}

const Playlist::Row* Playlist::rowAt(double y) const
{
    const double at = y - kRuler + scrollY();
    for (const auto& r : rows_)
        if (at >= r.y && at < r.y + r.h)
            return &r;
    return nullptr;
}

QRectF Playlist::trackRect(int track) const
{
    for (const auto& r : rows_)
        if (r.track == track && r.lane < 0)
            return {0, kRuler + r.y - scrollY(), static_cast<double>(width()), r.h};
    return {};
}

core::Ticks Playlist::snapped(double tick, bool floor) const
{
    const double g = static_cast<double>(snap_);
    return static_cast<core::Ticks>((floor ? std::floor(tick / g) : std::round(tick / g)) * g);
}

QRectF Playlist::clipRect(const core::Clip& c) const
{
    const auto row = trackRect(c.track);
    return {xOf(static_cast<double>(c.start)) + 1, row.top() + 3,
            std::max(6.0, static_cast<double>(s_.project().clipLength(c)) * tickWidth() - 2), std::max(0.0, row.height() - 6)};
}

int Playlist::clipAt(const QPointF& pos, Edge* edge) const
{
    const auto& clips = s_.project().playlist;
    for (int i = static_cast<int>(clips.size()) - 1; i >= 0; --i)
        if (const QRectF r = clipRect(clips[static_cast<std::size_t>(i)]); r.contains(pos)) {
            const double grip = std::min(8.0, r.width() / 4);
            if (edge)
                *edge = pos.x() > r.right() - grip ? Edge::Right : pos.x() < r.left() + grip ? Edge::Left : Edge::None;
            return i;
        }
    return -1;
}

void Playlist::placePattern(const QPointF& pos)
{
    const auto at = std::max<core::Ticks>(0, snapped(tickAt(pos.x()), true));
    const auto* row = rowAt(pos.y());
    if (!row || row->lane >= 0)
        return;
    const int track = row->track;
    const auto kind = s_.project().tracks[static_cast<std::size_t>(track)].kind;
    if (kind == core::TrackKind::Audio) {
        if (drag_ != Drag::Paint || pos == from_)
            Q_EMIT s_.message("Drag a sound here from the browser, or right-click to insert an audio file.");
        return;
    }
    const bool midi = kind == core::TrackKind::Midi;
    if (midi && pos != from_)
        return;   // one new clip per click, not one per bar the mouse crosses
    const auto length = midi ? core::kBarTicks : s_.pattern().length;
    for (const auto& c : s_.project().playlist)   // painting never stacks blocks
        if (c.track == track && c.start < at + length && c.start + s_.project().clipLength(c) > at)
            return;
    if (midi) {
        int made = -1;
        s_.edit("Insert note clip", [&](core::Project& p) { made = p.addMidiClip(track, at, length); }, merge_);
        openClip(made);
        selected_ = {made};
        return;
    }
    core::Clip clip;
    clip.patternId = s_.pattern().id;
    clip.track = track;
    clip.start = at;
    clip.length = length;
    s_.edit("Paint clips", [&](core::Project& p) { p.playlist.push_back(clip); }, merge_);
}

/// Selects what a clip plays, so the piano roll and the rack show it.
void Playlist::openClip(int index)
{
    const auto& project = s_.project();
    const auto c = project.playlist[static_cast<std::size_t>(index)];
    const auto t = project.tracks[static_cast<std::size_t>(c.track)];
    if (t.kind == core::TrackKind::Midi) {
        for (std::size_t i = 0; i < project.channels.size(); ++i)
            if (project.channels[i].id == t.channelId && static_cast<int>(i) != s_.channelIndex()) {
                s_.selectChannel(static_cast<int>(i));
                break;
            }
    } else if (t.insert >= 0) {
        s_.selectInsert(t.insert);
    }
    for (std::size_t i = 0; !isAudio(c) && i < project.patterns.size(); ++i)
        if (project.patterns[i].id == c.patternId && static_cast<int>(i) != s_.patternIndex()) {
            s_.selectPattern(static_cast<int>(i));
            break;
        }
}

void Playlist::slice(int clip, double tick, core::Ticks grid)
{
    const double g = static_cast<double>(grid);
    const auto at = static_cast<core::Ticks>(std::round(tick / g) * g);
    const auto& c = s_.project().playlist[static_cast<std::size_t>(clip)];
    if (at > c.start && at < c.start + s_.project().clipLength(c))
        s_.edit("Cut clip", [&](core::Project& p) { p.slice(clip, at); });
}

void Playlist::press(const QMouseEvent& e)
{
    from_ = e.position();
    merge_ = QString("list%1").arg(++gesture_);
    Edge edge = Edge::None;
    const int hit = clipAt(from_, &edge);
    if (e.button() == Qt::RightButton) {
        drag_ = Drag::Menu;   // a drag erases, a click opens the menu on release
        return;
    }
    if (tool_ == Tool::Slice) {
        if (hit >= 0)
            slice(hit, tickAt(from_.x()), snap_);
        return;
    }
    if (hit < 0) {
        selected_.clear();
        if (tool_ == Tool::Select || e.modifiers() & Qt::ControlModifier) {
            drag_ = Drag::Select;
            band_ = QRectF(from_, QSizeF());
        } else {
            drag_ = Drag::Paint;
            placePattern(from_);
        }
        return;
    }
    if (!selected_.contains(hit)) {
        if (!(e.modifiers() & Qt::ShiftModifier))
            selected_.clear();
        selected_.insert(hit);
    }
    grabbed_ = hit;
    drag_ = edge == Edge::Right ? Drag::Resize : edge == Edge::Left ? Drag::TrimLeft : Drag::Move;
    before_ = s_.project().playlist;
    openClip(hit);
    update();
}

void Playlist::move(const QMouseEvent& e)
{
    const QPointF pos = e.position();
    switch (drag_) {
    case Drag::Menu:
        if ((pos - from_).manhattanLength() < 6)
            break;
        drag_ = Drag::Erase;
        [[fallthrough]];
    case Drag::Erase:
        if (const int i = clipAt(pos, nullptr); i >= 0) {
            selected_.clear();
            s_.edit("Delete clips", [&](core::Project& p) { p.playlist.erase(p.playlist.begin() + i); }, merge_);
        }
        break;
    case Drag::Paint: placePattern(pos); break;
    case Drag::FadeIn:
    case Drag::FadeOut: {
        const bool in = drag_ == Drag::FadeIn;
        const auto& g = before_[static_cast<std::size_t>(grabbed_)];
        const double tick = tickAt(pos.x()) - static_cast<double>(g.start);
        const auto length = s_.project().clipLength(g);
        const auto fade = static_cast<core::Ticks>(in ? tick : static_cast<double>(length) - tick);
        s_.edit(in ? "Fade in" : "Fade out", [&](core::Project& p) {
            auto& c = p.playlist[static_cast<std::size_t>(grabbed_)];
            (in ? c.fadeIn : c.fadeOut) = std::clamp<core::Ticks>(fade, 0, length - (in ? g.fadeOut : g.fadeIn));
        }, merge_);
        QToolTip::showText(e.globalPosition().toPoint() + QPoint(14, -34),
                           QString("%1 s").arg(s_.project().ticksToSeconds(std::max<core::Ticks>(0, fade)), 0, 'f', 2), this);
        break;
    }
    case Drag::Select: {
        band_ = QRectF(from_, pos).normalized();
        selected_.clear();
        for (std::size_t i = 0; i < s_.project().playlist.size(); ++i)
            if (band_.intersects(clipRect(s_.project().playlist[i])))
                selected_.insert(static_cast<int>(i));
        update();
        break;
    }
    case Drag::Resize:
    case Drag::TrimLeft: {
        const bool right = drag_ == Drag::Resize;
        const auto& g = before_[static_cast<std::size_t>(grabbed_)];
        const double dt = (pos.x() - from_.x()) / tickWidth();
        const auto edge = g.start + (right ? s_.project().clipLength(g) : 0);
        const auto shift = std::abs(pos.x() - from_.x()) < 4 ? 0 : snapped(static_cast<double>(edge) + dt, false) - edge;
        s_.edit("Resize clips", [&](core::Project& p) {
            for (const int i : selected_) {
                auto& c = p.playlist[static_cast<std::size_t>(i)];
                c = before_[static_cast<std::size_t>(i)];
                const auto end = c.start + p.clipLength(c);
                if (right)
                    p.trim(c, c.start, std::max(c.start + core::kStepTicks, end + shift));
                else
                    p.trim(c, std::clamp<core::Ticks>(c.start + shift, 0, std::max<core::Ticks>(0, end - core::kStepTicks)), end);
                // A longer note clip has room for more notes, unless another clip repeats it.
                if (right && !isAudio(c) && p.tracks[static_cast<std::size_t>(c.track)].kind == core::TrackKind::Midi &&
                    std::count_if(p.playlist.begin(), p.playlist.end(), [&](const auto& x) { return x.patternId == c.patternId; }) == 1)
                    if (auto* pat = p.pattern(c.patternId))
                        pat->length = std::max(pat->length, c.offset + c.length);
            }
        }, merge_);
        break;
    }
    case Drag::Move: {
        const auto& g = before_[static_cast<std::size_t>(grabbed_)];
        const double dt = (pos.x() - from_.x()) / tickWidth();
        core::Ticks shift = std::abs(pos.x() - from_.x()) < 4 ? 0 : snapped(static_cast<double>(g.start) + dt, false) - g.start;
        const int over = trackAt(pos.y());
        int tracks = over < 0 ? 0 : over - g.track;
        for (const int i : selected_) {
            const auto& c = before_[static_cast<std::size_t>(i)];
            shift = std::max(shift, -c.start);
            if (!s_.project().accepts(c.track + tracks, c))
                tracks = 0;
        }
        s_.edit("Move clips", [&](core::Project& p) {
            for (const int i : selected_) {
                auto& c = p.playlist[static_cast<std::size_t>(i)];
                c.start = before_[static_cast<std::size_t>(i)].start + shift;
                c.track = before_[static_cast<std::size_t>(i)].track + tracks;
            }
        }, merge_);
        break;
    }
    case Drag::None: break;
    }
}

void Playlist::zoom(double factor, double x)
{
    const double tick = tickAt(x);
    barWidth_ = std::clamp(barWidth_ * factor, 14.0, 640.0);
    setExtent(static_cast<double>(s_.project().songLength() + 16 * core::kBarTicks) * tickWidth(), 0, laneRect().width(), 1);
    scrollTo(tick * tickWidth() - (x - kHead), scrollY());
    update();
}

void Playlist::keyPressEvent(QKeyEvent* e)
{
    if (e->matches(QKeySequence::SelectAll)) {
        for (std::size_t i = 0; i < s_.project().playlist.size(); ++i)
            selected_.insert(static_cast<int>(i));
        update();
    } else if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && !selected_.empty()) {
        const auto gone = selected_;
        selected_.clear();
        s_.edit("Delete clips", [&](core::Project& p) {
            for (auto it = gone.rbegin(); it != gone.rend(); ++it)
                p.playlist.erase(p.playlist.begin() + *it);
        });
    } else if (e->key() == Qt::Key_D && e->modifiers() & Qt::ControlModifier && !selected_.empty()) {
        std::vector<core::Clip> copy;
        core::Ticks lo = -1, hi = 0;
        for (const int i : selected_) {
            const auto& c = s_.project().playlist[static_cast<std::size_t>(i)];
            copy.push_back(c);
            lo = lo < 0 ? c.start : std::min(lo, c.start);
            hi = std::max(hi, c.start + s_.project().clipLength(c));
        }
        for (auto& c : copy)
            c.start += hi - lo;
        s_.edit("Repeat clips", [&](core::Project& p) { p.playlist.insert(p.playlist.end(), copy.begin(), copy.end()); });
        selected_.clear();
        for (std::size_t i = s_.project().playlist.size() - copy.size(); i < s_.project().playlist.size(); ++i)
            selected_.insert(static_cast<int>(i));
        update();
    } else {
        e->ignore();
    }
}

void Playlist::clipMenu(int index, double tick, QPoint at)
{
    if (!selected_.contains(index))
        selected_ = {index};
    openClip(index);
    update();
    const auto clip = s_.project().playlist[static_cast<std::size_t>(index)];
    const auto each = [this](const QString& label, const std::function<void(core::Project&, core::Clip&)>& change) {
        s_.edit(label, [&](core::Project& p) {
            for (const int i : selected_)
                if (auto& c = p.playlist[static_cast<std::size_t>(i)]; isAudio(c))
                    change(p, c);
        });
    };
    QMenu m(this);
    m.addAction("Cut here", this, [this, index, tick] { slice(index, tick, std::min(snap_, kFineGrid)); });
    if (isAudio(clip)) {
        auto* reverse = m.addAction("Reverse", this, [this, each] {
            each("Reverse clip", [this](core::Project& p, core::Clip& c) {
                // A clip longer than its sound would start with silence once it is turned round.
                if (const auto s = s_.bank().get(c.sample)) {
                    const auto rest = static_cast<core::Ticks>(s->seconds() * p.tempoBpm / 60.0 * core::kPpq) - c.offset;
                    if (rest > 0 && rest < p.clipLength(c))
                        c.length = rest;
                }
                c.reversed = !c.reversed;
            });
        });
        reverse->setCheckable(true);
        reverse->setChecked(clip.reversed);
        for (const bool in : {true, false}) {
            auto* sub = m.addMenu(in ? "Fade in" : "Fade out");
            for (const auto& [name, length] : {std::pair{"None", core::Ticks{0}}, std::pair{"1/16", core::kStepTicks}, std::pair{"1 beat", core::kPpq},
                                               std::pair{"Half a bar", core::kBarTicks / 2}, std::pair{"1 bar", core::kBarTicks},
                                               std::pair{"Whole clip", core::Ticks{-1}}})
                sub->addAction(name, this, [each, in, length = length] {
                    each(in ? "Fade in" : "Fade out", [&](core::Project& p, core::Clip& c) {
                        const auto all = p.clipLength(c), other = in ? c.fadeOut : c.fadeIn;
                        if (length < 0)
                            (in ? c.fadeOut : c.fadeIn) = 0;
                        (in ? c.fadeIn : c.fadeOut) = length < 0 ? all : std::min(length, all - other);
                    });
                });
        }
    } else {
        m.addAction("Open in the piano roll", this, [this] { Q_EMIT openPianoRoll(); });
        m.addAction("Give it notes of its own", this, [this, index] {
            s_.edit("Make clip unique", [&](core::Project& p) {
                auto& c = p.playlist[static_cast<std::size_t>(index)];
                if (const auto* from = p.pattern(c.patternId)) {
                    auto copy = *from;
                    copy.id = c.patternId = core::newId();
                    copy.name += " copy";
                    p.patterns.push_back(std::move(copy));
                }
            });
            openClip(index);
        });
    }
    m.addSeparator();
    m.addAction(selected_.size() > 1 ? "Delete clips" : "Delete", this, [this] {
        const auto gone = selected_;
        selected_.clear();
        s_.edit("Delete clips", [&](core::Project& p) {
            for (auto it = gone.rbegin(); it != gone.rend(); ++it)
                p.playlist.erase(p.playlist.begin() + *it);
        });
    });
    m.addSeparator();
    addInsertActions(m, clip.track + 1);
    m.exec(at);
}

void Playlist::addInsertActions(QMenu& m, int at)
{
    m.addAction("Insert MIDI track", this, [this, at] { s_.addTrack(core::TrackKind::Midi, at); });
    m.addAction("Insert audio track", this, [this, at] { s_.addTrack(core::TrackKind::Audio, at); });
    m.addAction("Insert pattern track", this, [this, at] { s_.addTrack(core::TrackKind::Pattern, at); });
}

void Playlist::timelineMenu(const QPointF& pos, QPoint at)
{
    const int track = trackAt(pos.y());
    QMenu m(this);
    addInsertActions(m, track < 0 ? -1 : track + 1);
    if (track >= 0) {
        const auto start = std::max<core::Ticks>(0, snapped(tickAt(pos.x()), true));
        const auto kind = s_.project().tracks[static_cast<std::size_t>(track)].kind;
        m.addSeparator();
        if (kind == core::TrackKind::Midi)
            m.addAction("Insert note clip here", this, [this, track, start] {
                int made = -1;
                s_.edit("Insert note clip", [&](core::Project& p) { made = p.addMidiClip(track, start, core::kBarTicks); });
                openClip(made);
            });
        else
            m.addAction("Insert audio file here…", this, [this, track, start] {
                const auto f = QFileDialog::getOpenFileName(this, "Insert audio", {}, "WAV files (*.wav *.WAV)");
                if (!f.isEmpty())
                    insertAudio(f.toStdString(), track, start);
            });
        addTrackActions(*m.addMenu("Track"), track);
    }
    m.exec(at);
}

void Playlist::automationMenu(QMenu& m, int insert)
{
    const auto& strip = s_.project().mixer[static_cast<std::size_t>(insert)];
    const bool sends = insert != 0 && insert != core::kReverbInsert && insert != core::kDelayInsert;
    for (const auto& info : core::stripParams()) {
        if (!sends && info.param >= core::StripParam::ReverbSend)
            continue;
        auto* a = m.addAction(info.name, this, [this, insert, param = info.param] { s_.automate(insert, param); });
        a->setCheckable(true);
        a->setChecked(strip.lane(info.param) != nullptr);
    }
}

void Playlist::renameTrack(int track)
{
    const auto k = static_cast<std::size_t>(track);
    const auto t = s_.project().tracks[k];
    bool ok = false;
    const auto name = QInputDialog::getText(this, "Rename track", "Name", QLineEdit::Normal, qs(t.name), &ok).trimmed().toStdString();
    if (!ok || name.empty())
        return;
    s_.edit("Rename track", [&](core::Project& p) {
        p.tracks[k].name = name;
        if (t.kind != core::TrackKind::Pattern && t.insert >= core::kFixedInserts)
            p.mixer[static_cast<std::size_t>(t.insert)].name = name;
        if (auto* c = p.channel(t.channelId))
            c->name = name;
    });
}

void Playlist::addTrackActions(QMenu& m, int track)
{
    const auto k = static_cast<std::size_t>(track);
    const auto t = s_.project().tracks[k];
    if (t.kind == core::TrackKind::Midi) {
        int channel = -1;
        for (std::size_t i = 0; i < s_.project().channels.size(); ++i)
            if (s_.project().channels[i].id == t.channelId)
                channel = static_cast<int>(i);
        if (channel >= 0) {
            auto* inst = m.addMenu("Instrument");
            const auto choose = [&](const QString& name, const std::string& uri) {
                auto* a = inst->addAction(name, this, [this, channel, uri, name] { s_.setInstrument(channel, uri, name); });
                a->setCheckable(true);
                a->setChecked(s_.project().channels[static_cast<std::size_t>(channel)].deviceUri == uri);
            };
            choose("Pluck synth", "freestudio:pluck");
            choose("808 bass", "freestudio:808");
            inst->addSeparator();
            int shown = 0;
            for (const auto* info : s_.registry().search({}))
                if (info->kind == plugins::PluginKind::Instrument && ++shown <= 40)
                    choose(qs(info->name), info->key());
            if (shown == 0)
                inst->addAction("No plugin instruments found")->setEnabled(false);
            else if (shown > 40)
                inst->addAction("Drag more from the browser's Plugins tab")->setEnabled(false);
            if (!s_.project().channels[static_cast<std::size_t>(channel)].deviceUri.starts_with("freestudio:"))
                m.addAction("Instrument controls…", this, [this, t] { showPluginControls(s_, t.channelId, instrumentName(s_, t), window()); });
        }
    }
    if (t.insert >= 0)
        automationMenu(*m.addMenu("Automate"), t.insert);
    m.addAction("Rename…", this, [this, track] { renameTrack(track); });
    m.addAction("Colour…", this, [this, k, t] {
        const auto c = QColorDialog::getColor(rgb(t.color), this, "Track colour");
        if (c.isValid())
            s_.edit("Colour track", [&](core::Project& p) {
                const auto value = c.rgb() & 0xFFFFFFu;
                p.tracks[k].color = value;
                if (t.insert >= core::kFixedInserts)
                    p.mixer[static_cast<std::size_t>(t.insert)].color = value;
                if (auto* ch = p.channel(t.channelId))
                    ch->color = value;
            });
    });
    m.addAction(t.kind == core::TrackKind::Pattern ? "Delete track" : "Delete track and its mixer channel", this, [this, track] {
        selected_.clear();
        s_.removeTrack(track);
    });
}

void Playlist::insertAudio(const std::string& source, int track, core::Ticks start)
{
    std::string error;
    const auto sample = s_.bank().get(source, &error);
    if (!sample) {
        Q_EMIT s_.message("Could not load " + qs(studio::sampleDisplayName(source)) + ": " + qs(error));
        return;
    }
    core::Clip clip;
    clip.sample = source;
    clip.track = track;
    clip.start = start;
    clip.length = std::max(core::kStepTicks, static_cast<core::Ticks>(sample->seconds() * s_.project().tempoBpm / 60.0 * core::kPpq));
    if (!s_.project().accepts(track, clip)) {
        Q_EMIT s_.message("Audio goes on an audio track. Drop it below the tracks to make one.");
        return;
    }
    s_.edit("Insert audio clip", [&](core::Project& p) { p.playlist.push_back(clip); });
}

void Playlist::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasFormat(kSampleMime) || e->mimeData()->hasFormat(kPluginMime) || e->mimeData()->hasUrls())
        e->acceptProposedAction();
}
void Playlist::dragMoveEvent(QDragMoveEvent* e) { e->acceptProposedAction(); }

void Playlist::dropEvent(QDropEvent* e)
{
    int track = trackAt(e->position().y());
    e->acceptProposedAction();
    if (e->mimeData()->hasFormat(kPluginMime)) {
        const auto* found = s_.registry().find(e->mimeData()->data(kPluginMime).toStdString());
        if (!found)
            return;
        const auto info = *found;
        const auto kind = track < 0 ? core::TrackKind::Pattern : s_.project().tracks[static_cast<std::size_t>(track)].kind;
        if (info.kind == plugins::PluginKind::Instrument) {   // onto a MIDI track, or a new one
            if (kind != core::TrackKind::Midi)
                track = s_.addTrack(core::TrackKind::Midi, track < 0 ? -1 : track + 1, qs(info.name));
            if (track < 0)
                return;
            const auto id = s_.project().tracks[static_cast<std::size_t>(track)].channelId;
            for (std::size_t i = 0; i < s_.project().channels.size(); ++i)
                if (s_.project().channels[i].id == id)
                    s_.setInstrument(static_cast<int>(i), info.key(), qs(info.name));
        } else if (kind != core::TrackKind::Pattern) {
            s_.selectInsert(s_.project().tracks[static_cast<std::size_t>(track)].insert);
            s_.addPluginEffect(info);
        } else {
            Q_EMIT s_.message("Drop effects on a MIDI or audio track, or add them to a mixer channel.");
        }
        return;
    }
    std::string source;
    if (e->mimeData()->hasFormat(kSampleMime))
        source = e->mimeData()->data(kSampleMime).toStdString();
    else if (const auto urls = e->mimeData()->urls(); !urls.isEmpty())
        source = urls.first().toLocalFile().toStdString();
    if (source.starts_with("freestudio:"))
        return;   // a built-in synth: those go in the rack
    if (!s_.bank().get(source)) {
        Q_EMIT s_.message("Only WAV files can go on the timeline.");
        return;
    }
    if (track < 0)
        track = s_.addTrack(core::TrackKind::Audio, -1, qs(studio::sampleDisplayName(source)));
    if (track >= 0)
        insertAudio(source, track, std::max<core::Ticks>(0, snapped(tickAt(e->position().x()), true)));
}

void Playlist::drawClip(QPainter& p, const core::Clip& c, bool selected)
{
    const auto& t = theme();
    const auto& project = s_.project();
    const QRectF r = clipRect(c);
    if (r.right() < kHead || r.left() > width())
        return;
    const auto& track = project.tracks[static_cast<std::size_t>(c.track)];
    const QColor base = rgb(track.color);
    const bool audio = !c.sample.empty();
    p.save();
    p.setOpacity(track.muted ? 0.4 : 1.0);
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, audio ? mix(t.bg2, base, 0.22) : mix(t.bg1, base, 0.92));
    g.setColorAt(1, audio ? mix(t.bg2, base, 0.12) : mix(t.bg1, base, 0.68));
    p.setPen(QPen(selected ? t.text : audio ? mix(t.bg2, base, 0.5) : base, selected ? 1.6 : 1));
    p.setBrush(g);
    p.drawRoundedRect(r, 6, 6);
    p.setClipRect(r.adjusted(2, 1, -2, -1), Qt::IntersectClip);
    const QColor ink = audio ? base : QColor(8, 10, 14);
    QString label;
    if (audio) {
        label = qs(studio::sampleDisplayName(c.sample));
        if (const auto s = s_.bank().get(c.sample)) {
            const double framesPerTick = 60.0 / project.tempoBpm / core::kPpq * s->sampleRate;
            const double length = static_cast<double>(project.clipLength(c)), offset = static_cast<double>(c.offset);
            const double fadeIn = static_cast<double>(c.fadeIn), fadeOut = static_cast<double>(c.fadeOut);
            const double mid = r.top() + 15 + (r.height() - 17) / 2, tall = (r.height() - 19) / 2;
            const auto level = [&](double tick) {
                double g = 1.0;
                if (tick < fadeIn)
                    g = std::sin(std::clamp(tick / fadeIn, 0.0, 1.0) * M_PI / 2);
                if (length - tick < fadeOut)
                    g *= std::sin(std::clamp((length - tick) / fadeOut, 0.0, 1.0) * M_PI / 2);
                return g;
            };
            p.setPen(QPen(withAlpha(base, 0.75), 1));
            const double dt = 2 / tickWidth();
            for (double x = std::max(r.left(), kHead); x < std::min<double>(r.right(), width()); x += 2) {
                const double tick = (x - r.left()) / tickWidth();
                const double at = (c.reversed ? offset + length - tick - dt : offset + tick) * framesPerTick, step = dt * framesPerTick / 12;
                float peak = 0;   // a few probes per pixel are plenty at this height
                for (int k = 0; k < 12; ++k)
                    if (const double f = at + step * k; f >= 0 && f < static_cast<double>(s->left.size()))
                        peak = std::max(peak, std::abs(s->left[static_cast<std::size_t>(f)]));
                const double h = std::max(0.5, static_cast<double>(peak) * tall * level(tick));
                p.drawLine(QPointF(x, mid - h), QPointF(x, mid + h));
            }
            p.setPen(QPen(t.text, 1.2));
            for (const bool in : {true, false}) {
                const double span = (in ? fadeIn : fadeOut);
                if (span <= 0)
                    continue;
                QPolygonF curve;
                for (int k = 0; k <= 16; ++k) {
                    const double tick = in ? span * k / 16 : length - span * k / 16;
                    curve << QPointF(r.left() + tick * tickWidth(), r.bottom() - 2 - (r.height() - 4) * std::sin(k / 16.0 * M_PI / 2));
                }
                p.drawPolyline(curve);
            }
        }
        if (c.reversed)
            label = "◀ " + label;
    } else if (const auto* pat = project.pattern(c.patternId)) {
        label = qs(pat->name);
        int lo = 127, hi = 0;
        std::vector<std::pair<int, const core::Note*>> notes;   // drums get one line per channel
        int row = 0;
        for (const auto& l : pat->lanes) {
            const auto* ch = project.channel(l.channelId);
            for (const auto& n : l.notes) {
                const int y = ch && ch->pianoRoll ? n.key : 60 - row * 2;
                notes.emplace_back(y, &n);
                lo = std::min(lo, y);
                hi = std::max(hi, y);
            }
            ++row;
        }
        const double span = std::max(4, hi - lo), top = r.top() + 16, tall = r.height() - 21;
        const double length = static_cast<double>(project.clipLength(c));
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(ink, 0.5));
        const double pass = static_cast<double>(pat->length);
        for (double base2 = -static_cast<double>(c.offset % pat->length); base2 < length; base2 += pass) {
            if (xOf(static_cast<double>(c.start) + base2 + pass) < kHead || xOf(static_cast<double>(c.start) + base2) > width())
                continue;
            for (const auto& [y, n] : notes)
                p.drawRect(QRectF(xOf(static_cast<double>(c.start) + base2 + static_cast<double>(n->start)) + 1, top + (hi - y) / span * tall,
                                  std::max(1.5, static_cast<double>(n->length) * tickWidth() - 1), 2));
        }
    }
    p.setPen(ink);
    p.setFont(t.ui(10, QFont::Bold));
    p.drawText(QRectF(std::max(r.left(), kHead) + 7, r.top() + 1, r.width() - 10, 15), Qt::AlignVCenter, label);
    p.restore();
}

void Playlist::paint(QPainter& p)
{
    const auto& t = theme();
    const auto& project = s_.project();
    const QRectF lanes = laneRect();
    const int tracks = static_cast<int>(project.tracks.size());
    const double content = rows_.empty() ? 0.0 : rows_.back().y + rows_.back().h;
    setExtent(static_cast<double>(project.songLength() + 8 * core::kBarTicks) * tickWidth(), content + 40, lanes.width(), lanes.height());

    // Lanes and grid
    p.save();
    p.setClipRect(lanes);
    p.setRenderHint(QPainter::Antialiasing, false);
    for (const auto& row : rows_) {
        const double y = kRuler + row.y - scrollY();
        if (row.lane >= 0)
            p.fillRect(QRectF(kHead, y, lanes.width(), row.h), withAlpha(t.bg0, 0.55));
        p.setPen(mix(t.bg1, t.line, 0.8));
        p.drawLine(QPointF(kHead, y + row.h), QPointF(width(), y + row.h));
    }
    const core::Ticks grain = barWidth_ > 90 ? core::kPpq : barWidth_ > 24 ? core::kBarTicks : 4 * core::kBarTicks;
    for (core::Ticks x = static_cast<core::Ticks>(std::max(0.0, tickAt(kHead))) / grain * grain; xOf(static_cast<double>(x)) < width(); x += grain) {
        const double px = xOf(static_cast<double>(x));
        p.setPen(x % (4 * core::kBarTicks) == 0 ? t.line2 : x % core::kBarTicks == 0 ? t.line : mix(t.bg1, t.line, 0.5));
        p.drawLine(QPointF(px, kRuler), QPointF(px, std::min<double>(height(), kRuler + content - scrollY())));
    }
    p.setRenderHint(QPainter::Antialiasing);
    for (std::size_t i = 0; i < project.playlist.size(); ++i)
        if (const auto& c = project.playlist[i]; c.track >= 0 && c.track < tracks)
            drawClip(p, c, selected_.contains(static_cast<int>(i)));
    if (project.playlist.empty()) {
        p.setPen(t.mute);
        p.drawText(lanes, Qt::AlignCenter, "Click to place the current pattern, or right-click to insert a track");
    }
    for (const auto& row : rows_)
        if (row.lane >= 0)
            paintLane(p, row);
    if (drag_ == Drag::Select) {
        p.setPen(QPen(t.accent, 1, Qt::DashLine));
        p.setBrush(withAlpha(t.accent, 0.1));
        p.drawRect(band_);
    }
    p.restore();

    // Ruler
    p.fillRect(QRectF(0, 0, width(), kRuler), t.bg1);
    p.save();
    p.setClipRect(QRectF(kHead, 0, lanes.width(), height()));
    const bool region = project.loopEnd > project.loopStart;
    if (region) {
        const QRectF r(xOf(static_cast<double>(project.loopStart)), 0,
                       static_cast<double>(project.loopEnd - project.loopStart) * tickWidth(), kRuler);
        p.fillRect(r, withAlpha(t.accent, s_.loop() ? 0.16 : 0.05));
        p.fillRect(QRectF(r.left(), kRuler, r.width(), height() - kRuler), withAlpha(t.accent, 0.025));
    }
    p.setFont(t.digits(10));
    const int every = barWidth_ > 26 ? 1 : 4;
    for (core::Ticks bar = static_cast<core::Ticks>(std::max(0.0, tickAt(kHead))) / core::kBarTicks / every * every;
         xOf(static_cast<double>(bar * core::kBarTicks)) < width(); bar += every) {
        const double px = xOf(static_cast<double>(bar * core::kBarTicks));
        const bool in = region && bar * core::kBarTicks >= project.loopStart && bar * core::kBarTicks < project.loopEnd;
        p.setPen(t.line);
        p.drawLine(QPointF(px, 5), QPointF(px, kRuler));
        p.setPen(in ? t.accent : t.mute);
        p.drawText(QRectF(px + 5, 0, 60, kRuler), Qt::AlignVCenter, QString::number(bar + 1));
    }
    if (s_.songMode()) {
        const double x = xOf(s_.position());
        p.fillRect(QRectF(x - 3, kRuler, 7, height()), withAlpha(t.accent, 0.12));
        p.fillRect(QRectF(x, 0, 1.6, height()), t.accent);
        p.setPen(Qt::NoPen);
        p.setBrush(t.accent);
        p.drawPolygon(QPolygonF{{x - 6, 0}, {x + 7.5, 0}, {x + 0.8, 9}});
    }
    p.restore();
    p.setPen(t.line);
    p.drawLine(QPointF(0, kRuler), QPointF(width(), kRuler));

    if (lanes.width() > 20) {
        auto& r = zone(QRectF(kHead, 0, lanes.width(), kRuler), "Click to move the playhead, drag to loop a section, double-click to loop the whole song");
        r.press = [this](const QMouseEvent& e) {
            loopFrom_ = std::max<core::Ticks>(0, snapped(tickAt(e.position().x()), false));
            from_ = e.position();
            merge_ = QString("loop%1").arg(++gesture_);
            s_.seek(static_cast<double>(loopFrom_));
            if (!s_.songMode())
                s_.setSongMode(true), s_.seek(static_cast<double>(loopFrom_));
        };
        r.move = [this](const QMouseEvent& e) {
            if (std::abs(e.position().x() - from_.x()) < 6)
                return;
            const auto to = std::max<core::Ticks>(0, snapped(tickAt(e.position().x()), false));
            if (to != loopFrom_)
                s_.edit("Set loop", [&](core::Project& q) {
                    q.loopStart = std::min(loopFrom_, to);
                    q.loopEnd = std::max(loopFrom_, to);
                }, merge_);
        };
        r.doubleClick = [this](const QMouseEvent&) { s_.edit("Clear loop", [](core::Project& q) { q.loopStart = q.loopEnd = 0; }); };
        auto& z = zone(lanes);
        Edge edge = Edge::None;
        const int over = lanes.contains(mouse()) ? clipAt(mouse(), &edge) : -1;
        z.cursor = tool_ == Tool::Slice ? Qt::SplitHCursor : over < 0 ? Qt::CrossCursor : edge != Edge::None ? Qt::SizeHorCursor : Qt::SizeAllCursor;
        z.press = [this](const QMouseEvent& e) { press(e); };
        z.move = [this](const QMouseEvent& e) { move(e); };
        z.release = [this](const QMouseEvent& e) {
            const bool menu = drag_ == Drag::Menu;
            drag_ = Drag::None;
            band_ = {};
            if (!menu)
                return;
            // Queued, so the click is over before the menu's own event loop starts.
            QMetaObject::invokeMethod(this, [this, pos = from_, at = e.globalPosition().toPoint()] {
                if (const int i = clipAt(pos, nullptr); i >= 0)
                    clipMenu(i, tickAt(pos.x()), at);
                else
                    timelineMenu(pos, at);
            }, Qt::QueuedConnection);
        };
        z.doubleClick = [this](const QMouseEvent& e) {
            if (const int i = clipAt(e.position(), nullptr); i >= 0 && !isAudio(s_.project().playlist[static_cast<std::size_t>(i)])) {
                openClip(i);
                Q_EMIT openPianoRoll();
            }
        };

        // Fade handles on the top corners of audio clips
        for (std::size_t i = 0; i < project.playlist.size() && tool_ != Tool::Slice; ++i) {
            const auto& c = project.playlist[i];
            const auto box = clipRect(c);
            if (!isAudio(c) || c.track >= tracks || box.width() < 40 || box.top() < kRuler)
                continue;
            const bool lit = selected_.contains(static_cast<int>(i)) || box.contains(mouse());
            for (const bool in : {true, false}) {
                const double x = in ? box.left() + static_cast<double>(c.fadeIn) * tickWidth() : box.right() - static_cast<double>(c.fadeOut) * tickWidth();
                const QRectF grip(std::clamp(x - 5, box.left(), box.right() - 10), box.top(), 10, 10);
                if (grip.left() < kHead || !lit)
                    continue;
                p.setPen(QPen(t.bg0, 1));
                p.setBrush(t.text);
                p.drawRoundedRect(grip.adjusted(2, 2, -2, -2), 2, 2);
                auto& h = zone(grip, in ? "Drag to fade in" : "Drag to fade out");
                h.cursor = Qt::PointingHandCursor;
                h.press = [this, i, in](const QMouseEvent& e) {
                    if (e.button() != Qt::LeftButton)
                        return;
                    merge_ = QString("fade%1").arg(++gesture_);
                    grabbed_ = static_cast<int>(i);
                    selected_ = {grabbed_};
                    before_ = s_.project().playlist;
                    from_ = e.position();
                    drag_ = in ? Drag::FadeIn : Drag::FadeOut;
                };
                h.move = [this](const QMouseEvent& e) { move(e); };
                h.release = [this](const QMouseEvent&) { drag_ = Drag::None; };
            }
        }
        for (const auto& row : rows_) {
            const QRectF area = QRectF(kHead, kRuler + row.y - scrollY(), lanes.width(), row.h).intersected(lanes);
            if (row.lane < 0 || area.isEmpty())
                continue;
            auto& a = zone(area);
            a.cursor = Qt::CrossCursor;
            a.press = [this, row](const QMouseEvent& e) { lanePress(row, e); };
            a.move = [this](const QMouseEvent& e) { laneMove(e); };
            a.release = [this](const QMouseEvent&) { point_ = -1; };
        }
    }

    // Track heads
    p.save();
    p.setClipRect(QRectF(0, kRuler, kHead, lanes.height()));
    p.fillRect(QRectF(0, kRuler, kHead, lanes.height()), t.bg1);
    for (const auto& row : rows_) {
        const double y = kRuler + row.y - scrollY();
        if (y + row.h < kRuler || y > height())
            continue;
        if (row.lane < 0)
            paintHead(p, row.track);
        else
            paintLaneHead(p, row);
        p.setPen(mix(t.bg1, t.line, 0.8));
        p.drawLine(QPointF(0, y + row.h), QPointF(kHead, y + row.h));
    }
    p.setPen(t.line);
    p.drawLine(QPointF(kHead, kRuler), QPointF(kHead, height()));
    p.restore();
}

void Playlist::paintHead(QPainter& p, int track)
{
    const auto& t = theme();
    const auto k = static_cast<std::size_t>(track);
    const auto& tr = s_.project().tracks[k];
    const auto r = trackRect(track);
    const double y = r.top(), h = r.height(), mid = r.center().y();
    const bool own = tr.kind != core::TrackKind::Pattern;
    // A track with its own strip shares that strip's mute and solo, so the mixer always agrees.
    const auto* strip = tr.insert >= 0 ? &s_.project().mixer[static_cast<std::size_t>(tr.insert)] : nullptr;
    const bool muted = strip ? strip->muted : tr.muted, solo = strip ? strip->solo : tr.solo;
    if (own && tr.insert == s_.insert())
        p.fillRect(QRectF(0, y, kHead, h), withAlpha(t.accent, 0.07));
    p.setPen(Qt::NoPen);
    p.setBrush(withAlpha(rgb(tr.color), muted ? 0.35 : 1));
    p.drawRoundedRect(QRectF(10, y + 11, 4, h - 22), 2, 2);
    const double buttons = strip ? 69 : 46, room = kHead - buttons - 26;
    p.setPen(muted ? t.dim : t.text);
    p.setFont(t.ui(12, QFont::DemiBold));
    p.drawText(QRectF(22, own ? y + 10 : y, room, own ? 18 : h), Qt::AlignVCenter, p.fontMetrics().elidedText(qs(tr.name), Qt::ElideRight, static_cast<int>(room)));
    if (own) {
        const auto what = tr.kind == core::TrackKind::Midi ? "MIDI · " + instrumentName(s_, tr) : QString("Audio");
        p.setPen(t.mute);
        p.setFont(t.ui(9.5));
        p.drawText(QRectF(22, y + 29, room, 14), Qt::AlignVCenter, p.fontMetrics().elidedText(what, Qt::ElideRight, static_cast<int>(room)));
    }
    if (y < kRuler - 6)
        return;
    auto& head = zone(QRectF(0, y, kHead - buttons, h), own ? "Click to select its instrument and mixer channel, right-click for more" : "Right-click for more");
    head.press = [this, k](const QMouseEvent&) {
        const auto x = s_.project().tracks[k];
        for (std::size_t i = 0; i < s_.project().channels.size(); ++i)
            if (x.kind == core::TrackKind::Midi && s_.project().channels[i].id == x.channelId) {
                s_.selectChannel(static_cast<int>(i));
                return;
            }
        if (x.insert >= 0)
            s_.selectInsert(x.insert);
    };
    head.doubleClick = [this, track](const QMouseEvent&) { renameTrack(track); };
    head.menu = [this, track](QPoint at) {
        QMenu m(this);
        addTrackActions(m, track);
        m.addSeparator();
        addInsertActions(m, track + 1);
        m.exec(at);
    };
    p.setFont(t.ui(9.5, QFont::Bold));
    if (strip) {
        const int insert = tr.insert;
        const bool any = !strip->automation.empty(), open = any && !folded_.contains(insert);
        button(p, QRectF(kHead - 69, mid - 9, 18, 18), "A", open, [this, insert, any] {
            if (any) {
                if (!folded_.erase(insert))
                    folded_.insert(insert);
                layoutRows();
                update();
                return;
            }
            QMetaObject::invokeMethod(this, [this, insert] {
                QMenu m(this);
                automationMenu(m, insert);
                m.exec(QCursor::pos());
            }, Qt::QueuedConnection);
        }, any ? "Show or hide the automation of this track" : "Automate a pot or the fader of this track", ButtonLook::Plain, Icon::None, t.accent2);
    }
    button(p, QRectF(kHead - 46, mid - 9, 18, 18), "M", muted, [this, k] {
        const int insert = s_.project().tracks[k].insert;
        if (insert >= 0)
            s_.editInsert(insert, "Mute track", [](core::MixerInsert& x) { x.muted = !x.muted; });
        else
            s_.edit("Mute track", [k](core::Project& q) { q.tracks[k].muted = !q.tracks[k].muted; });
    }, "Mute", ButtonLook::Plain, Icon::None, t.gold);
    button(p, QRectF(kHead - 25, mid - 9, 18, 18), "S", solo, [this, k] {
        const int insert = s_.project().tracks[k].insert;
        if (insert >= 0)
            s_.editInsert(insert, "Solo track", [](core::MixerInsert& x) { x.solo = !x.solo; });
        else
            s_.edit("Solo track", [k](core::Project& q) { q.tracks[k].solo = !q.tracks[k].solo; });
    }, "Solo");
}

// ------------------------------------------------------------------ automation lanes

namespace {
double laneY(const core::StripParamInfo& info, double top, double height, double value)
{
    const double lo = static_cast<double>(info.min), hi = static_cast<double>(info.max);
    return top + kLanePad + (height - 2 * kLanePad) * (1.0 - (value - lo) / (hi - lo));
}
double laneValue(const core::StripParamInfo& info, double top, double height, double y)
{
    const double lo = static_cast<double>(info.min), hi = static_cast<double>(info.max);
    return lo + (hi - lo) * std::clamp(1.0 - (y - top - kLanePad) / (height - 2 * kLanePad), 0.0, 1.0);
}
} // namespace

void Playlist::paintLane(QPainter& p, const Row& row)
{
    const auto& t = theme();
    const auto& strip = s_.project().mixer[static_cast<std::size_t>(row.insert)];
    const auto& lane = strip.automation[static_cast<std::size_t>(row.lane)];
    const auto& info = core::info(lane.param);
    const double top = kRuler + row.y - scrollY();
    if (top + row.h < kRuler || top > height())
        return;
    const QColor color = lane.enabled ? rgb(strip.color) : t.dim;
    const auto y = [&](float v) { return laneY(info, top, row.h, static_cast<double>(v)); };
    if (info.min < 0) {
        p.setPen(QPen(t.line, 1, Qt::DotLine));
        p.drawLine(QPointF(kHead, y(0)), QPointF(width(), y(0)));
    }
    QPolygonF line;
    line << QPointF(kHead, y(lane.at(tickAt(kHead), strip.*info.field)));
    for (const auto& pt : lane.points)
        if (const double x = xOf(static_cast<double>(pt.tick)); x > kHead && x < width())
            line << QPointF(x, y(pt.value));
    line << QPointF(width(), y(lane.at(tickAt(width()), strip.*info.field)));
    auto area = line;
    area << QPointF(width(), top + row.h) << QPointF(kHead, top + row.h);
    p.setPen(Qt::NoPen);
    p.setBrush(withAlpha(color, 0.10));
    p.drawPolygon(area);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color, 1.6, lane.enabled ? Qt::SolidLine : Qt::DashLine));
    p.drawPolyline(line);
    p.setPen(QPen(color, 1.4));
    for (const auto& pt : lane.points)
        if (const double x = xOf(static_cast<double>(pt.tick)); x > kHead - 6 && x < width() + 6) {
            p.setBrush(t.bg1);
            p.drawEllipse(QPointF(x, y(pt.value)), 3.6, 3.6);
        }
}

void Playlist::paintLaneHead(QPainter& p, const Row& row)
{
    const auto& t = theme();
    const auto& strip = s_.project().mixer[static_cast<std::size_t>(row.insert)];
    const auto& lane = strip.automation[static_cast<std::size_t>(row.lane)];
    const auto& info = core::info(lane.param);
    const double y = kRuler + row.y - scrollY();
    p.fillRect(QRectF(0, y, kHead, row.h), withAlpha(t.bg0, 0.55));
    p.setPen(lane.enabled ? t.text : t.dim);
    p.setFont(t.ui(10.5, QFont::DemiBold));
    const auto name = row.track < 0 ? qs(strip.name) + " · " + info.name : QString(info.name);
    p.drawText(QRectF(28, y + 9, kHead - 80, 16), Qt::AlignVCenter, p.fontMetrics().elidedText(name, Qt::ElideRight, static_cast<int>(kHead) - 80));
    p.setPen(t.mute);
    p.setFont(t.digits(9.5));
    p.drawText(QRectF(28, y + 26, kHead - 80, 14), Qt::AlignVCenter, lane.enabled ? stripText(lane.param, s_.stripValue(row.insert, lane.param)) : QString("off"));
    if (y < kRuler - 8)
        return;
    const auto change = [this, row, param = lane.param](const QString& label, const std::function<void(core::MixerInsert&, core::AutomationLane&)>& f) {
        s_.editInsert(row.insert, label, [&](core::MixerInsert& m) {
            if (auto* l = m.lane(param))
                f(m, *l);
        });
    };
    p.setFont(t.ui(9, QFont::Bold));
    button(p, QRectF(kHead - 52, y + 16, 24, 18), lane.enabled ? "On" : "Off", lane.enabled,
           [change] { change("Switch automation", [](auto&, auto& l) { l.enabled = !l.enabled; }); }, "Turn this automation on or off", ButtonLook::Plain,
           Icon::None, t.accent2);
    button(p, QRectF(kHead - 25, y + 16, 18, 18), "×", false, [change] {
        change("Delete automation", [](core::MixerInsert& m, core::AutomationLane& l) {
            std::erase_if(m.automation, [param = l.param](const auto& x) { return x.param == param; });
        });
    }, "Delete this automation");
}

void Playlist::lanePress(const Row& row, const QMouseEvent& e)
{
    const auto& lane = s_.project().mixer[static_cast<std::size_t>(row.insert)].automation[static_cast<std::size_t>(row.lane)];
    const auto& info = core::info(lane.param);
    const double top = kRuler + row.y - scrollY();
    laneRow_ = row;
    point_ = -1;
    merge_ = QString("auto%1").arg(++gesture_);
    for (std::size_t i = 0; i < lane.points.size(); ++i)
        if (const QPointF at(xOf(static_cast<double>(lane.points[i].tick)), laneY(info, top, row.h, static_cast<double>(lane.points[i].value)));
            (at - e.position()).manhattanLength() < 11)
            point_ = static_cast<int>(i);
    const auto edit = [&](const QString& label, const std::function<void(std::vector<core::AutomationPoint>&)>& f) {
        s_.editInsert(row.insert, label, [&](core::MixerInsert& m) { f(m.automation[static_cast<std::size_t>(row.lane)].points); }, merge_);
    };
    if (e.button() == Qt::RightButton) {
        if (const int gone = std::exchange(point_, -1); gone >= 0 && lane.points.size() > 1)
            edit("Delete automation point", [gone](auto& p) { p.erase(p.begin() + gone); });
        return;
    }
    if (point_ >= 0)
        return;
    const auto tick = std::max<core::Ticks>(0, static_cast<core::Ticks>(std::round(tickAt(e.position().x()) / kFineGrid)) * kFineGrid);
    const auto value = static_cast<float>(laneValue(info, top, row.h, e.position().y()));
    edit("Add automation point", [&](auto& p) {
        const auto at = std::upper_bound(p.begin(), p.end(), tick, [](core::Ticks x, const auto& q) { return x < q.tick; });
        point_ = static_cast<int>(at - p.begin());
        p.insert(at, {tick, value});
    });
}

void Playlist::laneMove(const QMouseEvent& e)
{
    if (point_ < 0)
        return;
    const auto& strip = s_.project().mixer[static_cast<std::size_t>(laneRow_.insert)];
    const auto param = strip.automation[static_cast<std::size_t>(laneRow_.lane)].param;
    const double value = laneValue(core::info(param), kRuler + laneRow_.y - scrollY(), laneRow_.h, e.position().y());
    const auto tick = static_cast<core::Ticks>(std::round(tickAt(e.position().x()) / kFineGrid)) * kFineGrid;
    s_.editInsert(laneRow_.insert, "Move automation point", [&](core::MixerInsert& m) {
        auto& p = m.automation[static_cast<std::size_t>(laneRow_.lane)].points;
        const auto i = static_cast<std::size_t>(point_);
        const core::Ticks lo = i > 0 ? p[i - 1].tick : 0, hi = i + 1 < p.size() ? p[i + 1].tick : std::max(tick, lo);
        p[i] = {std::clamp(tick, lo, hi), static_cast<float>(value)};
    }, merge_);
    QToolTip::showText(e.globalPosition().toPoint() + QPoint(14, -34), stripText(param, value), this);
}

} // namespace freestudio::app
