#include "MainWindow.hpp"

#include "AudioDialog.hpp"
#include "Bars.hpp"
#include "Browser.hpp"
#include "ChannelRack.hpp"
#include "Mixer.hpp"
#include "Panel.hpp"
#include "Perform.hpp"
#include "PianoRoll.hpp"
#include "Playlist.hpp"
#include "RigView.hpp"

#include <QAbstractSpinBox>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressDialog>
#include <QScrollArea>
#include <QSettings>
#include <QTextEdit>
#include <QUrl>

#include <algorithm>

namespace freestudio::app {

namespace {
QScrollArea* scrolled(QWidget* w)
{
    auto* a = new QScrollArea;
    a->setWidgetResizable(true);
    a->setFrameShape(QFrame::NoFrame);
    a->setWidget(w);
    a->setFocusPolicy(Qt::NoFocus);
    return a;
}

QSplitter* splitter(Qt::Orientation o, std::initializer_list<QWidget*> widgets)
{
    auto* s = new QSplitter(o);
    s->setHandleWidth(8);
    s->setChildrenCollapsible(false);
    for (auto* w : widgets)
        s->addWidget(w);
    return s;
}

/// Semitone of a typing key counted from Z, or -1. Z row and Q row are two piano octaves.
int typedNote(int key)
{
    static constexpr int lower[] = {Qt::Key_Z, Qt::Key_S, Qt::Key_X, Qt::Key_D, Qt::Key_C, Qt::Key_V, Qt::Key_G, Qt::Key_B, Qt::Key_H, Qt::Key_N, Qt::Key_J, Qt::Key_M};
    static constexpr int upper[] = {Qt::Key_Q, Qt::Key_2, Qt::Key_W, Qt::Key_3, Qt::Key_E, Qt::Key_R, Qt::Key_5, Qt::Key_T, Qt::Key_6, Qt::Key_Y, Qt::Key_7, Qt::Key_U, Qt::Key_I};
    if (const auto* i = std::find(std::begin(lower), std::end(lower), key); i != std::end(lower))
        return static_cast<int>(i - lower);
    if (const auto* i = std::find(std::begin(upper), std::end(upper), key); i != std::end(upper))
        return 12 + static_cast<int>(i - upper);
    return -1;
}

bool typingInto(const QWidget* w)
{
    return qobject_cast<const QLineEdit*>(w) || qobject_cast<const QTextEdit*>(w) || qobject_cast<const QAbstractSpinBox*>(w) ||
           qobject_cast<const QComboBox*>(w);
}
} // namespace

MainWindow::MainWindow(Studio& studio) : s_(studio)
{
    auto* root = new QWidget;
    root->setObjectName("root");
    setCentralWidget(root);
    auto* box = new QVBoxLayout(root);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(0);

    auto* header = new QWidget;
    auto* bar = new QHBoxLayout(header);
    bar->setContentsMargins(12, 3, 12, 3);
    bar->setSpacing(10);
    auto* menus = new QMenuBar;
    menus->setNativeMenuBar(false);
    menus->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
    bar->addWidget(menus, 0, Qt::AlignVCenter);
    bar->addWidget(new TransportBar(s_), 1);
    for (const auto* name : {"Make", "Studio", "Mix", "Perform"}) {
        auto* b = new QPushButton(name);
        b->setObjectName("chip");
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(QString("F%1").arg(spaceButtons_.size() + 5));
        const auto space = static_cast<Space>(spaceButtons_.size());
        connect(b, &QPushButton::clicked, this, [this, space] { setWorkspace(space); });
        spaceButtons_ << b;
        bar->addWidget(b);
    }
    box->addWidget(header);
    buildPanels();
    auto* body = new QWidget;
    auto* bodyBox = new QVBoxLayout(body);
    bodyBox->setContentsMargins(8, 4, 8, 8);
    bodyBox->addWidget(columns_);
    box->addWidget(body, 1);
    auto* status = new StatusBar(s_);
    status->openAudioSettings = [this] { AudioDialog(s_, this).exec(); };
    box->addWidget(status);
    buildMenus(*menus);

    g_midiLearn = [this](const QString& target, const QString& name) {
        s_.learnMidi(target);
        Q_EMIT s_.message("Move the control that should drive " + name);
    };
    connect(&s_, &Studio::projectChanged, this, &MainWindow::updateTitle);
    updateTitle();
    qApp->installEventFilter(this);
    rack_->setFocusPolicy(Qt::ClickFocus);
    rack_->setFocus();   // not the search field, so Space plays from the start

    const auto screen = this->screen()->availableGeometry().size();
    resize(std::min(1920, screen.width() - 40), std::min(1200, screen.height() - 60));
    QSettings settings;
    restoreGeometry(settings.value("window/geometry").toByteArray());
    const int fallback = screen.width() >= 1800 && screen.height() >= 1000 ? 1 : 0;
    setWorkspace(static_cast<Space>(std::clamp(settings.value("window/workspace", fallback).toInt(), 0, 3)));
}

void MainWindow::buildPanels()
{
    browser_ = new Browser(s_);

    auto* rackPanel = new Panel("Channel rack");
    auto* rack = new ChannelRack(s_);
    rackPanel->setContent(scrolled(rack), 1);
    rackPanel->setContent(new ChannelInspector(s_), 0);
    auto* steps = rackPanel->addChip("Steps 16");
    steps->setToolTip("Pattern length");
    connect(steps, &QPushButton::clicked, this, [this, steps] {
        QMenu m(this);
        for (const int n : {16, 32, 64, 128})
            m.addAction(QString("%1 steps (%2 bars)").arg(n).arg(n / 16), this, [this, n] {
                s_.editPattern("Change pattern length", [n](core::Pattern& p) { p.length = n * core::kStepTicks; });
            });
        m.exec(steps->mapToGlobal(QPoint(0, steps->height() + 2)));
    });
    auto* swing = rackPanel->addChip("Swing");
    connect(swing, &QPushButton::clicked, this, [this, swing] {
        QMenu m(this);
        for (const int v : {50, 54, 58, 62, 66, 70, 75})
            m.addAction(v == 50 ? QString("50% (straight)") : QString("%1%").arg(v), this, [this, v] {
                s_.edit("Change swing", [v](core::Project& p) { p.swing = v; });
            });
        m.exec(swing->mapToGlobal(QPoint(0, swing->height() + 2)));
    });
    auto* add = rackPanel->addChip("+ Add channel", false, "pink");
    connect(add, &QPushButton::clicked, this, [this, add] { addChannelMenu(add->mapToGlobal(QPoint(0, add->height() + 2))); });
    const auto rackTitle = [this, rackPanel, steps, swing] {
        rackPanel->setSubtitle(qs(s_.pattern().name));
        steps->setText(QString("Steps %1").arg(s_.pattern().length / core::kStepTicks));
        swing->setText(QString("Swing %1%").arg(qRound(s_.project().swing)));
    };
    rack_ = rackPanel;

    auto* pianoPanel = new Panel("Piano roll");
    auto* piano = new PianoRoll(s_);
    piano->addChips(*pianoPanel);
    pianoPanel->setContent(piano->frame());
    piano_ = pianoPanel;
    const auto showPiano = [this, piano] {
        if (!piano_->isVisible())
            setWorkspace(Space::Make);
        piano->setFocus();
    };
    connect(rack, &ChannelRack::openPianoRoll, this, showPiano);
    const auto pianoTitle = [this, pianoPanel] { pianoPanel->setSubtitle(s_.channel() ? qs(s_.channel()->name) : QString()); };

    auto* listPanel = new Panel("Playlist");
    auto* list = new Playlist(s_);
    list->addChips(*listPanel);
    listPanel->setContent(list->frame());
    playlist_ = listPanel;
    connect(list, &Playlist::openPianoRoll, this, showPiano);
    const auto listTitle = [this, listPanel] { listPanel->setSubtitle(QString("%1 bars").arg(s_.project().songLength() / core::kBarTicks)); };

    auto* mixPanel = new Panel("Mixer");
    mixPanel->setContent(scrolled(new Mixer(s_)));
    mixer_ = mixPanel;

    auto* rigPanel = new Panel("Effects");
    auto* rigView = new RigView(s_);
    rigView->addChips(*rigPanel);
    rigPanel->setContent(scrolled(rigView));
    rig_ = rigPanel;

    auto* padsPanel = new Panel("Pads");
    padsPanel->setContent(new PadsView(s_));
    pads_ = padsPanel;
    const auto padsTitle = [this, padsPanel] { padsPanel->setSubtitle(s_.midiName().isEmpty() ? QString("mouse and keyboard") : s_.midiName()); };

    auto* deckPanel = new Panel("Scratch deck");
    auto* deck = new DeckView(s_);
    deck->addChips(*deckPanel);
    deckPanel->setContent(deck);
    deck_ = deckPanel;

    for (const auto& f : {std::function<void()>(rackTitle), std::function<void()>(pianoTitle), std::function<void()>(listTitle)}) {
        connect(&s_, &Studio::projectChanged, this, f);
        connect(&s_, &Studio::selectionChanged, this, f);
        f();
    }
    connect(&s_, &Studio::devicesChanged, this, padsTitle);
    padsTitle();

    top_ = splitter(Qt::Horizontal, {rack_, piano_});
    bottom_ = splitter(Qt::Horizontal, {mixer_, rig_});
    centre_ = splitter(Qt::Vertical, {top_, playlist_, bottom_});
    right_ = splitter(Qt::Vertical, {pads_, deck_});
    columns_ = splitter(Qt::Horizontal, {browser_, centre_, right_});
    columns_->setStretchFactor(1, 1);
}

void MainWindow::setWorkspace(Space space)
{
    space_ = space;
    spaceButtons_[static_cast<int>(space)]->setChecked(true);
    const bool make = space == Space::Make, all = space == Space::Studio, mix = space == Space::Mix, perform = space == Space::Perform;
    browser_->setVisible(!mix && !perform);
    rack_->setVisible(make || all || perform);
    piano_->setVisible(make || all);
    playlist_->setVisible(all || mix);
    mixer_->setVisible(all || mix);
    rig_->setVisible(all || mix);
    right_->setVisible(all || perform);
    top_->setVisible(!mix);
    bottom_->setVisible(all || mix);
    // Make stacks the rack over the piano roll, so both get the full width on a laptop.
    top_->setOrientation(make ? Qt::Vertical : Qt::Horizontal);
    right_->setOrientation(perform ? Qt::Horizontal : Qt::Vertical);
    columns_->setSizes(perform ? QList<int>{0, 480, 1000} : QList<int>{250, 1200, 310});
    top_->setSizes(make ? QList<int>{560, 440} : QList<int>{490, 510});
    centre_->setSizes(all ? QList<int>{390, 300, 300} : QList<int>{500, 480, 420});
    bottom_->setSizes({805, 520});
    right_->setSizes(perform ? QList<int>{500, 500} : QList<int>{420, 600});
}

void MainWindow::buildMenus(QMenuBar& bar)
{
    const auto shortcut = [](QAction* a, const QKeySequence& k) {
        a->setShortcut(k);
        return a;
    };
    auto* file = bar.addMenu("File");
    shortcut(file->addAction("New project", this, [this] { if (mayDiscard()) s_.newProject(); }), QKeySequence::New);
    shortcut(file->addAction("Open…", this, [this] {
        const auto dir = QFileDialog::getExistingDirectory(this, "Open a project folder (.fsproj)", QSettings().value("lastFolder", QDir::homePath()).toString());
        if (!dir.isEmpty())
            openPath(dir);
    }), QKeySequence::Open);
    file->addAction("Open the demo beat", this, [this] { if (mayDiscard()) s_.openDemo(); });
    file->addSeparator();
    shortcut(file->addAction("Save", this, [this] { save(false); }), QKeySequence::Save);
    shortcut(file->addAction("Save as…", this, [this] { save(true); }), QKeySequence("Ctrl+Shift+S"));
    file->addSeparator();
    file->addAction("Export song to WAV…", this, [this] { exportAudio(true); });
    file->addAction("Export this pattern to WAV…", this, [this] { exportAudio(false); });
    file->addSeparator();
    shortcut(file->addAction("Quit", this, &QWidget::close), QKeySequence("Ctrl+Q"));

    auto* edit = bar.addMenu("Edit");
    auto* undo = shortcut(edit->addAction("Undo", &s_, &Studio::undo), QKeySequence::Undo);
    auto* redo = edit->addAction("Redo", &s_, &Studio::redo);
    redo->setShortcuts({QKeySequence("Ctrl+Shift+Z"), QKeySequence("Ctrl+Y")});
    connect(edit, &QMenu::aboutToShow, this, [this, undo, redo] {
        undo->setText(s_.undoLabel().isEmpty() ? "Undo" : "Undo: " + s_.undoLabel());
        redo->setText(s_.redoLabel().isEmpty() ? "Redo" : "Redo: " + s_.redoLabel());
    });
    connect(edit, &QMenu::aboutToHide, this, [undo, redo] {
        undo->setText("Undo");
        redo->setText("Redo");
    });

    auto* patterns = bar.addMenu("Patterns");
    connect(patterns, &QMenu::aboutToShow, this, [this, patterns] {
        patterns->clear();
        TransportBar::fillPatternMenu(*patterns, s_, this);
    });
    patterns->addAction("…");   // replaced when it opens; an empty menu would not open at all

    auto* view = bar.addMenu("View");
    for (int i = 0; i < 4; ++i)
        shortcut(view->addAction(spaceButtons_[i]->text(), this, [this, i] { setWorkspace(static_cast<Space>(i)); }), QKeySequence(Qt::Key_F5 + i));
    view->addSeparator();
    auto* themes = view->addMenu("Theme");
    connect(themes, &QMenu::aboutToShow, this, [this, themes] {
        themes->clear();
        for (const auto& t : ThemeManager::instance().available()) {
            auto* a = themes->addAction(t.name, this, [id = t.id] { ThemeManager::instance().use(id); });
            a->setCheckable(true);
            a->setChecked(t.id == theme().id);
        }
        themes->addSeparator();
        themes->addAction("Open my themes folder", this, [] {
            QDir().mkpath(ThemeManager::userFolder());
            QDesktopServices::openUrl(QUrl::fromLocalFile(ThemeManager::userFolder()));
        });
    });
    themes->addAction("…");

    auto* options = bar.addMenu("Options");
    options->addAction("Audio settings…", this, [this] { AudioDialog(s_, this).exec(); });
    options->addAction("Rescan plugins", this, [this] { s_.scanPlugins(true); });
    options->addAction("Keyboard shortcuts", this, &MainWindow::showShortcuts);
}

void MainWindow::addChannelMenu(QPoint at)
{
    QMenu m(this);
    m.addAction("808 bass", this, [this] { s_.addSynth("freestudio:808"); });
    m.addAction("Pluck synth", this, [this] { s_.addSynth("freestudio:pluck"); });
    m.addAction("WAV file…", this, [this] {
        for (const auto& f : QFileDialog::getOpenFileNames(this, "Add samples", {}, "WAV files (*.wav *.WAV)"))
            s_.addSampler(f.toStdString());
    });
    m.addSeparator();
    QMap<QString, QMenu*> groups;
    for (const auto& b : studio::SampleBank::builtins()) {
        const auto group = QString::fromUtf8(b.group.data(), static_cast<int>(b.group.size()));
        auto*& into = groups[group];
        if (!into)
            into = m.addMenu(group);
        into->addAction(QString::fromUtf8(b.name.data(), static_cast<int>(b.name.size())), this, [this, uri = std::string(b.uri)] { s_.addSampler(uri); });
    }
    auto* plug = m.addMenu("Plugin instruments");
    int shown = 0;
    for (const auto* info : s_.registry().search({})) {
        if (info->kind != plugins::PluginKind::Instrument)
            continue;
        if (++shown > 40) {
            plug->addAction("More in the browser's Plugins tab")->setEnabled(false);
            break;
        }
        plug->addAction(qs(info->name), this, [this, copy = *info] { s_.addPluginChannel(copy); });
    }
    if (shown == 0)
        plug->addAction("None found")->setEnabled(false);
    m.exec(at);
}

bool MainWindow::mayDiscard()
{
    if (!s_.modified())
        return true;
    const auto answer = QMessageBox::question(this, "Unsaved changes", QString("Save the changes to \"%1\" first?").arg(s_.title()),
                                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && save(false));
}

void MainWindow::openPath(const QString& folder)
{
    if (!mayDiscard())
        return;
    if (s_.open(folder))
        QSettings().setValue("lastFolder", QFileInfo(folder).absolutePath());
}

bool MainWindow::save(bool askWhere)
{
    QString folder = s_.folder();
    if (askWhere || folder.isEmpty()) {
        const auto start = QSettings().value("lastFolder", QDir::homePath()).toString() + "/" + (folder.isEmpty() ? "My beat" : QFileInfo(folder).completeBaseName()) + ".fsproj";
        // A project is a folder, which the desktop's own save dialogs would refuse to "overwrite".
        QFileDialog d(this, "Save project", start, "FreeStudio projects (*.fsproj)");
        d.setAcceptMode(QFileDialog::AcceptSave);
        d.setOption(QFileDialog::DontUseNativeDialog);
        d.setOption(QFileDialog::DontConfirmOverwrite);
        d.selectFile(QFileInfo(start).fileName());
        if (d.exec() != QDialog::Accepted || d.selectedFiles().isEmpty())
            return false;
        folder = d.selectedFiles().first();
        if (!folder.endsWith(".fsproj"))
            folder += ".fsproj";
        if (folder != s_.folder() && QFileInfo::exists(folder) &&
            QMessageBox::question(this, "Replace project", QString("\"%1\" already exists. Replace it?").arg(QFileInfo(folder).fileName())) != QMessageBox::Yes)
            return false;
        QSettings().setValue("lastFolder", QFileInfo(folder).absolutePath());
    }
    return s_.save(folder);
}

void MainWindow::exportAudio(bool song)
{
    auto path = QFileDialog::getSaveFileName(this, "Export audio", QDir::homePath() + "/" + s_.title() + ".wav", "WAV files (*.wav)");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".wav", Qt::CaseInsensitive))
        path += ".wav";
    QProgressDialog progress("Rendering…", "Cancel", 0, 100, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(300);
    const double rate = s_.audio().actualConfig().sampleRate;
    const auto error = s_.exportWav(path, song, rate > 0 ? rate : 48000.0, [&progress](double done) {
        progress.setValue(std::min(99, static_cast<int>(done * 100)));   // also keeps the window alive
        return !progress.wasCanceled();
    });
    progress.reset();
    Q_EMIT s_.message(error.isEmpty() ? "Exported " + QFileInfo(path).fileName() : error);
}

void MainWindow::showShortcuts()
{
    QMessageBox::information(this, "Keyboard shortcuts",
                             "<table cellpadding='3'>"
                             "<tr><td><b>Space</b></td><td>Play or stop</td></tr>"
                             "<tr><td><b>L</b></td><td>Switch between pattern and song</td></tr>"
                             "<tr><td><b>Z S X D C …</b> and <b>Q 2 W 3 E …</b></td><td>Play the selected channel like a piano</td></tr>"
                             "<tr><td><b>[</b> and <b>]</b></td><td>Octave down and up</td></tr>"
                             "<tr><td><b>F5 to F8</b></td><td>Make, Studio, Mix, Perform</td></tr>"
                             "<tr><td><b>Ctrl+Z</b>, <b>Ctrl+Shift+Z</b></td><td>Undo, redo</td></tr>"
                             "<tr><td><b>Ctrl+S</b></td><td>Save</td></tr>"
                             "<tr><td><b>Right-click a knob</b></td><td>Type a value, reset it, or learn a MIDI control</td></tr>"
                             "<tr><td><b>Shift while dragging</b></td><td>Fine control</td></tr>"
                             "</table>");
}

void MainWindow::updateTitle() { setWindowTitle(QString("%1%2 - FreeStudio").arg(s_.modified() ? "*" : "", s_.title())); }

void MainWindow::releaseKeys()
{
    for (const auto& h : std::as_const(held_))
        s_.node().noteOff(h.channel, h.key);
    held_.clear();
}

bool MainWindow::eventFilter(QObject* watched, QEvent* e)
{
    if (e->type() == QEvent::ApplicationDeactivate || e->type() == QEvent::WindowDeactivate)
        releaseKeys();
    // A click anywhere else leaves the search field, so Space plays again.
    if (e->type() == QEvent::MouseButtonPress && watched->isWidgetType())
        if (auto* field = QApplication::focusWidget(); field && field->window() == this && typingInto(field) && watched != field &&
                                                       !field->isAncestorOf(static_cast<QWidget*>(watched)))
            field->clearFocus();
    // Key events visit the QWindow first and then the focused widget: act on the widget one only.
    if ((e->type() != QEvent::KeyPress && e->type() != QEvent::KeyRelease) || !watched->isWidgetType())
        return QMainWindow::eventFilter(watched, e);
    auto* k = static_cast<QKeyEvent*>(e);
    if (e->type() == QEvent::KeyRelease) {
        if (!k->isAutoRepeat() && held_.contains(k->key())) {
            const auto h = held_.take(k->key());
            s_.node().noteOff(h.channel, h.key);
            return true;
        }
        return QMainWindow::eventFilter(watched, e);
    }
    if (QApplication::activePopupWidget() || QApplication::activeModalWidget() || QApplication::activeWindow() != this ||
        typingInto(QApplication::focusWidget()) || (k->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier)))
        return QMainWindow::eventFilter(watched, e);
    if (k->isAutoRepeat())
        return typedNote(k->key()) >= 0 || k->key() == Qt::Key_Space;
    switch (k->key()) {
    case Qt::Key_Space: s_.togglePlay(); return true;
    case Qt::Key_L: s_.setSongMode(!s_.songMode()); return true;
    case Qt::Key_BracketLeft:
    case Qt::Key_BracketRight:
        octave_ = std::clamp(octave_ + (k->key() == Qt::Key_BracketLeft ? -1 : 1), -3, 3);
        Q_EMIT s_.message(QString("Keyboard octave %1%2").arg(octave_ > 0 ? "+" : "").arg(octave_));
        return true;
    case Qt::Key_Escape:
        if (!s_.learning().isEmpty()) {
            s_.learnMidi({});
            Q_EMIT s_.message("MIDI learn cancelled");
            return true;
        }
        break;
    default:
        if (const int n = typedNote(k->key()); n >= 0 && s_.channel() && !held_.contains(k->key())) {
            const Held h{s_.channelIndex(), std::clamp(studio::defaultKey(*s_.channel()) + octave_ * 12 + n, 0, 127)};
            held_.insert(k->key(), h);
            s_.node().noteOn(h.channel, h.key, 0.85f);
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, e);
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    if (!mayDiscard()) {
        e->ignore();
        return;
    }
    QSettings settings;
    settings.setValue("window/geometry", saveGeometry());
    settings.setValue("window/workspace", static_cast<int>(space_));
    e->accept();
}

} // namespace freestudio::app
