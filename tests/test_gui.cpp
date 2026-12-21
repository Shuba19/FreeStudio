// Drives the real window: clicks steps, plays, scratches, saves. Runs on Qt's offscreen platform
// with the dummy audio clock. Set FREESTUDIO_TEST_SHOTS to a folder to keep screenshots.
#include "check.hpp"

#include "Browser.hpp"
#include "ChannelRack.hpp"
#include "MainWindow.hpp"
#include "Mixer.hpp"
#include "Perform.hpp"
#include "PianoRoll.hpp"
#include "Playlist.hpp"
#include "RigView.hpp"

#include "freestudio/rig/ChainPreset.hpp"
#include "freestudio/rig/Presets.hpp"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>

#include <cmath>
#include <functional>

using namespace freestudio;
using namespace freestudio::app;

namespace {

void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

bool waitFor(const std::function<bool()>& done, int ms = 3000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        wait(10);
    return done();
}

void mouse(QWidget* w, QEvent::Type type, QPointF at, Qt::MouseButton button = Qt::LeftButton)
{
    const bool up = type == QEvent::MouseButtonRelease, move = type == QEvent::MouseMove;
    QMouseEvent e(type, at, w->mapToGlobal(at), move ? Qt::NoButton : button, up ? Qt::NoButton : Qt::MouseButtons(button), Qt::NoModifier);
    QCoreApplication::sendEvent(w, &e);
}

void drag(QWidget* w, QPointF from, QPointF to, int steps = 8)
{
    mouse(w, QEvent::MouseButtonPress, from);
    for (int i = 1; i <= steps; ++i) {
        mouse(w, QEvent::MouseMove, from + (to - from) * i / steps);
        wait(5);
    }
    mouse(w, QEvent::MouseButtonRelease, to);
    wait(20);
}

void click(QWidget* w, QPointF at, Qt::MouseButton b = Qt::LeftButton)
{
    mouse(w, QEvent::MouseButtonPress, at, b);
    wait(15);
    mouse(w, QEvent::MouseButtonRelease, at, b);
    wait(30);
}

void key(QWidget* w, int k, bool down, Qt::KeyboardModifiers m = Qt::NoModifier)
{
    QKeyEvent e(down ? QEvent::KeyPress : QEvent::KeyRelease, k, m);
    QCoreApplication::sendEvent(w, &e);
}

/// Right-clicks and picks an entry by name ("Automate/Pan" opens the submenu's action).
bool pick(QWidget* w, QPointF at, const QString& path)
{
    bool found = false;
    QTimer poll;
    int tries = 0;
    QObject::connect(&poll, &QTimer::timeout, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu)
            return;
        auto* level = menu;
        QAction* hit = nullptr;
        for (const auto& part : path.split('/')) {
            hit = nullptr;
            for (auto* a : level ? level->actions() : QList<QAction*>{})
                if (a->text() == part)
                    hit = a;
            level = hit ? hit->menu() : nullptr;
        }
        poll.stop();
        menu->close();
        if (hit) {
            found = true;
            hit->trigger();
        }
    });
    poll.start(10);
    click(w, at, Qt::RightButton);
    while (poll.isActive() && ++tries < 200)
        wait(10);
    wait(30);
    return found;
}

void shot(QWidget& w, const QString& name)
{
    const auto dir = qEnvironmentVariable("FREESTUDIO_TEST_SHOTS");
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    w.grab().save(dir + "/" + name + ".png");
}

std::size_t noteCount(const core::Project& p)
{
    std::size_t n = 0;
    for (const auto& pattern : p.patterns)
        for (const auto& lane : pattern.lanes)
            n += lane.notes.size();
    return n;
}

/// Middle of the bottom-left pad, from the layout in PadsView::paint().
QPointF pad1(const QWidget& pads)
{
    const double w = std::min<double>(pads.width() - 24, (pads.height() - 92) * 1.25), cell = (w - 24) / 4;
    const double h = std::clamp((pads.height() - 110) / 4.0, 34.0, cell);
    return {(pads.width() - w) / 2 + cell / 2, 42 + 3 * (h + 8) + h / 2};
}

} // namespace

int main(int argc, char** argv)
{
    // Never touch the developer's own settings or sound card.
    QTemporaryDir home;
    CHECK(home.isValid());
    qputenv("HOME", home.path().toUtf8());
    for (const char* v : {"XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME"})
        qputenv(v, (home.path() + "/" + v).toUtf8());
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    io::AudioConfig dummy;
    dummy.backend = io::BackendKind::Dummy;
    QDir().mkpath(home.path() + "/XDG_CONFIG_HOME/freestudio");
    CHECK(io::saveAudioConfig(io::defaultAudioSettingsPath(), dummy));

    QApplication app(argc, argv);
    QApplication::setOrganizationName("freestudio");
    QApplication::setApplicationName("FreeStudioTest");
    QApplication::setStyle("Fusion");
    (void)ThemeManager::instance();
    Studio s;
    QString lastMessage;
    QObject::connect(&s, &Studio::message, [&](const QString& m) { lastMessage = m; });
    MainWindow w(s);
    w.resize(1920, 1200);
    w.setWorkspace(MainWindow::Space::Studio);
    w.show();
    w.activateWindow();
    wait(100);

    auto* rack = w.findChild<ChannelRack*>();
    auto* piano = w.findChild<PianoRoll*>();
    auto* mixer = w.findChild<Mixer*>();
    auto* pads = w.findChild<PadsView*>();
    auto* deck = w.findChild<DeckView*>();
    CHECK(rack && piano && mixer && pads && deck && w.findChild<Playlist*>() && w.findChild<RigView*>() && w.findChild<Browser*>());

    // The shortcuts work right away: nothing that takes text has the focus.
    CHECK(!qobject_cast<QLineEdit*>(QApplication::focusWidget()));

    // A step in the rack: one click adds a note, Ctrl+Z takes it back.
    {
        const auto before = noteCount(s.project());
        const QPointF second(222 + (rack->width() - 234) * 1.5 / 16, 8 + 15);   // kick, step 2
        click(rack, second);
        const auto after = noteCount(s.project());
        CHECK(after == before + 1 || after + 1 == before);
        CHECK(s.modified());
        s.undo();
        CHECK(noteCount(s.project()) == before);
        s.redo();
        CHECK(noteCount(s.project()) == after);
        s.undo();
    }

    // Space plays, and the mixer meters move.
    {
        key(rack, Qt::Key_Space, true);
        key(rack, Qt::Key_Space, false);
        CHECK(waitFor([&] { return s.playing(); }));
        double top = 0;
        const auto hits = s.node().hits(0);
        CHECK(waitFor([&] {
            top = std::max(top, static_cast<double>(s.node().takePeak(0, 0)));
            return top > 0.05 && s.node().hits(0) > hits;
        }));
        wait(700);
        shot(w, "studio");
        s.stop();
        CHECK(waitFor([&] { return !s.playing(); }));
    }

    // Computer keys and pads play notes.
    {
        s.selectChannel(0);
        wait(40);
        auto hits = s.node().hits(0);
        key(rack, Qt::Key_Z, true);
        CHECK(waitFor([&] { return s.node().hits(0) == hits + 1; }));
        key(rack, Qt::Key_Z, false);
        hits = s.node().hits(0);
        click(pads, pad1(*pads));
        CHECK(waitFor([&] { return s.node().hits(0) == hits + 1; }));
    }

    // Recording pads writes notes where they were played.
    {
        const auto before = noteCount(s.project());
        s.addPattern();
        s.setRecording(true);
        if (!s.playing())
            s.togglePlay();
        CHECK(waitFor([&] { return s.playing(); }));
        wait(150);
        click(pads, pad1(*pads));
        CHECK(waitFor([&] { return noteCount(s.project()) == before + 1; }));
        s.setRecording(false);
        s.stop();
        s.selectPattern(0);
        wait(50);
    }

    // Draw a note in the piano roll.
    {
        int melodic = -1;
        for (std::size_t i = 0; i < s.project().channels.size(); ++i)
            if (s.project().channels[i].pianoRoll)
                melodic = static_cast<int>(i);
        CHECK(melodic >= 0);
        s.selectChannel(melodic);
        s.addPattern();
        wait(40);
        const auto before = noteCount(s.project());
        click(piano, QPointF(200, 120));
        CHECK(noteCount(s.project()) == before + 1);
        click(piano, QPointF(200, 120), Qt::RightButton);
        CHECK(noteCount(s.project()) == before);
        s.selectPattern(0);
    }

    // Scratching moves the record both ways.
    {
        const QPointF c(deck->width() / 2.0, 46 + 80);
        const double at = s.node().deck.seconds();
        drag(deck, c + QPointF(50, -30), c + QPointF(50, 40), 20);
        CHECK(waitFor([&] { return std::abs(s.node().deck.seconds() - at) > 0.05; }));
    }

    // Timeline: tracks from the right-click menu, clips, fades and automation.
    {
        auto* list = w.findChild<Playlist*>();
        const auto before = s.project();
        const double empty = list->height() - 8;
        const auto tracks = before.tracks.size();
        CHECK(pick(list, {500, empty}, "Insert MIDI track"));
        CHECK(pick(list, {500, empty}, "Insert audio track"));
        CHECK(s.project().tracks.size() == tracks + 2 && s.project().mixer.size() == before.mixer.size() + 2);
        const auto midi = s.project().tracks[tracks], audio = s.project().tracks[tracks + 1];
        CHECK(midi.kind == core::TrackKind::Midi && audio.kind == core::TrackKind::Audio);
        CHECK(s.project().channel(midi.channelId) != nullptr);

        // Scrolled to the end, the last rows sit at the bottom.
        wait(40);
        QWheelEvent wheel({300, 100}, list->mapToGlobal(QPointF(300, 100)), {}, {0, -120 * 40}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(list, &wheel);
        wait(40);
        shot(w, "timeline-empty");
        const auto rowOf = [&](const QString& tip) {   // finds a track by its strip being selected on a head click
            for (double y = 30; y < list->height(); y += 6) {
                s.selectInsert(1);
                click(list, {60, y});
                if (s.project().mixer[static_cast<std::size_t>(s.insert())].name == tip.toStdString())
                    return y + 20;
            }
            return -1.0;
        };
        const double my = rowOf(qs(midi.name));
        CHECK(my > 0);
        CHECK(s.channel() && s.channel()->id == midi.channelId);
        const auto clips = s.project().playlist.size();
        click(list, {190, my});   // an empty spot draws a clip with notes of its own
        CHECK(s.project().playlist.size() == clips + 1);
        CHECK(s.pattern().lanes.size() == 1 && s.pattern().lanes[0].channelId == midi.channelId);
        s.editPattern("notes", [&](core::Pattern& p) { p.laneFor(midi.channelId).notes.push_back({0, core::kPpq, 64, 0.9f}); });

        const double ay = rowOf(qs(audio.name));
        CHECK(ay > 0);
        s.edit("Drop", [&](core::Project& p) {
            core::Clip c;
            c.sample = "builtin:crash";
            c.track = static_cast<int>(tracks + 1);
            c.length = 2 * core::kBarTicks;
            p.playlist.push_back(c);
        });
        const auto clip = [&]() -> const core::Clip& { return s.project().playlist[clips + 1]; };
        wait(40);
        CHECK(pick(list, {200, ay}, "Reverse"));
        CHECK(clip().reversed);
        CHECK(pick(list, {200, ay}, "Fade in/1 beat"));
        CHECK(clip().fadeIn == core::kPpq);
        CHECK(pick(list, {200, ay}, "Cut here"));
        CHECK(s.project().playlist.size() == clips + 3);

        // Every pot and the fader can be automated.
        for (const auto& i : core::stripParams()) {
            CHECK(pick(list, {60, my}, QString("Automate/%1").arg(i.name)));
            CHECK(s.project().mixer[static_cast<std::size_t>(midi.insert)].lane(i.param) != nullptr);
            s.undo();
        }
        const double again = rowOf(qs(audio.name));   // the lanes that came and went moved the rows
        CHECK(pick(list, {60, again}, "Automate/Pan"));
        const auto* lane = s.project().mixer[static_cast<std::size_t>(audio.insert)].lane(core::StripParam::Pan);
        CHECK(lane != nullptr);
        if (!lane)
            TEST_MAIN_END();
        const auto points = [&] { return s.project().mixer[static_cast<std::size_t>(audio.insert)].lane(core::StripParam::Pan)->points; };
        const auto had = points().size();
        wait(60);
        const double ly = list->height() - 25;   // the new lane scrolled into view, last
        drag(list, {400, ly}, {460, ly - 12});
        CHECK(points().size() == had + 1);
        CHECK(points().back().value > 0.1f);
        shot(w, "timeline");
        w.setWorkspace(MainWindow::Space::Mix);
        wait(60);
        shot(w, "timeline-mix");
        w.setWorkspace(MainWindow::Space::Studio);
        wait(40);

        s.removeTrack(static_cast<int>(tracks + 1));
        s.removeTrack(static_cast<int>(tracks));
        CHECK(s.project().tracks == before.tracks && s.project().mixer == before.mixer);
        CHECK(s.project().channels.size() == before.channels.size());
    }

    // Pedals: the footswitch bypasses, dragging reorders, both can be undone.
    {
        w.setWorkspace(MainWindow::Space::Mix);
        auto* view = w.findChild<RigView*>();
        s.selectInsert(3);
        wait(40);
        auto& board = s.node().rig(3);
        CHECK(board.size() >= 2);
        const auto first = std::string(board.at(0).info().id);
        constexpr double top = 58 + 10;   // below the live strip
        click(view, {10 + 46, top + 134 - 20});
        CHECK(board.at(0).bypassed());
        s.undo();
        CHECK(!board.at(0).bypassed());
        drag(view, {10 + 46, top + 78}, {10 + 92 + 12 + 46, top + 78});
        CHECK(board.at(1).info().id == first);
        s.undo();
        CHECK(board.at(0).info().id == first);
        // Live playing opens an input, follows the selected channel and is off again on a second click.
        CHECK(s.liveInsert() == -1);
        click(view, {46, 17});
        CHECK(s.liveInsert() == 3);
        CHECK(!s.audio().wantedConfig().inputChannels.empty());
        s.selectInsert(4);
        wait(40);
        click(view, {46, 17});
        CHECK(s.liveInsert() == 4);
        click(view, {46, 17});
        CHECK(s.liveInsert() == -1);
        s.selectInsert(3);
        const auto preset = rig::fromJson(rig::builtinPresets().front().json);
        CHECK(preset.has_value());
        s.editRig(3, "Load rig", [&](rig::Pedalboard& b) { CHECK(rig::apply(*preset, b).empty()); });
        CHECK(board.size() == preset->chain.size());
        w.setWorkspace(MainWindow::Space::Studio);
        wait(60);
        s.setLiveInsert(3);
        wait(60);
        shot(w, "rig");
        s.setLiveInsert(-1);
        s.undo();

        // A VST3 effect loads into the same chain.
        const auto* gain = [&]() -> const plugins::PluginInfo* {
            CHECK(waitFor([&] { return !s.scanning(); }, 20000));
            s.scanPlugins(true);
            CHECK(waitFor([&] { return !s.scanning(); }, 20000));
            for (const auto* i : s.registry().search({}))
                if (i->format == plugins::PluginFormat::Vst3 && i->kind != plugins::PluginKind::Instrument)
                    return i;
            return nullptr;
        }();
        CHECK(gain != nullptr);
        if (gain) {
            s.addPluginEffect(*gain);
            wait(100);
            const auto running = s.plugin(s.project().mixer[3].plugins.back().id);
            CHECK(running && running->state() == plugins::SandboxState::Running);
            s.undo();
        }
    }

    // Every workspace and theme draws, also at laptop size.
    for (const auto& [space, name] : {std::pair{MainWindow::Space::Make, "make"}, std::pair{MainWindow::Space::Mix, "mix"},
                                      std::pair{MainWindow::Space::Perform, "perform"}}) {
        w.setWorkspace(space);
        wait(60);
        shot(w, name);
    }
    w.resize(1366, 740);
    for (const auto& [space, name] : {std::pair{MainWindow::Space::Make, "make-small"}, std::pair{MainWindow::Space::Studio, "studio-small"},
                                      std::pair{MainWindow::Space::Mix, "mix-small"}, std::pair{MainWindow::Space::Perform, "perform-small"}}) {
        w.setWorkspace(space);
        wait(60);
        CHECK(w.width() <= 1366 && w.height() <= 740);
        shot(w, name);
    }
    CHECK(ThemeManager::instance().available().size() >= 2);
    const auto accent = theme().accent;
    ThemeManager::instance().use("ember");
    wait(30);
    CHECK(theme().accent != accent);
    w.setWorkspace(MainWindow::Space::Make);
    wait(60);
    shot(w, "ember");
    ThemeManager::instance().use("default");

    // Save, start over, open again, export.
    {
        const auto folder = home.path() + "/beat.fsproj";
        CHECK(s.save(folder));
        CHECK(!s.modified());
        const auto saved = s.project();
        s.newProject();
        CHECK(!(s.project() == saved));
        CHECK(s.open(folder));
        CHECK(noteCount(s.project()) == noteCount(saved) && s.project().channels.size() == saved.channels.size());
        const auto wav = home.path() + "/beat.wav";
        CHECK(s.exportWav(wav, false, 48000.0, [](double) { return true; }).isEmpty());
        CHECK(QFile(wav).size() > 48000);
    }
    TEST_MAIN_END();
}
