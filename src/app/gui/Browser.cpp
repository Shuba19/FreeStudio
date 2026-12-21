#include "Browser.hpp"

#include "freestudio/rig/ChainPreset.hpp"
#include "freestudio/rig/Presets.hpp"

#include <QButtonGroup>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMimeData>
#include <QSettings>

#include <algorithm>
#include <cmath>

namespace freestudio::app {

namespace {
constexpr int kKind = Qt::UserRole, kData = Qt::UserRole + 1;
enum Kind { Group, Sound, Synth, Plugin, Preset, Folder };

QTreeWidgetItem* item(const QString& text, Kind kind, const QString& data = {})
{
    auto* i = new QTreeWidgetItem({text});
    i->setData(0, kKind, kind);
    i->setData(0, kData, data);
    if (kind == Group || kind == Folder)
        i->setForeground(0, theme().text);
    i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable |
                (kind == Sound || kind == Synth || kind == Plugin ? Qt::ItemIsDragEnabled : Qt::NoItemFlags));
    return i;
}
} // namespace

QMimeData* BrowserTree::mimeData(const QList<QTreeWidgetItem*>& items) const
{
    if (items.isEmpty())
        return nullptr;
    auto* m = new QMimeData;
    m->setData(items.first()->data(0, kKind).toInt() == Plugin ? kPluginMime : kSampleMime, items.first()->data(0, kData).toString().toUtf8());
    return m;
}

PreviewStrip::PreviewStrip(Studio& studio, QWidget* parent) : Surface(parent), s_(studio) { setFixedHeight(112); }

void PreviewStrip::show(const QString& source)
{
    source_ = source;
    std::string error;
    sample_ = s_.bank().get(source.toStdString(), &error);
    if (sample_)
        s_.node().preview(sample_);
    else
        Q_EMIT s_.message("Cannot play this file: " + qs(error));
    update();
}

void PreviewStrip::paint(QPainter& p)
{
    const auto& t = theme();
    const QRectF r(10, 4, width() - 20, height() - 14);
    p.setPen(t.line);
    p.setBrush(t.bg0);
    p.drawRoundedRect(r, 9, 9);
    if (!sample_) {
        p.setPen(t.mute);
        p.setFont(t.ui(11));
        p.drawText(r.adjusted(12, 0, -12, 0), Qt::AlignCenter | Qt::TextWordWrap, "Click a sound to hear it, double-click to add it to the rack.");
        return;
    }
    p.setFont(t.ui(11, QFont::DemiBold));
    p.setPen(t.text);
    p.drawText(QRectF(r.left() + 10, r.top() + 6, r.width() - 70, 16), Qt::AlignVCenter,
               p.fontMetrics().elidedText(qs(studio::sampleDisplayName(source_.toStdString())), Qt::ElideMiddle, static_cast<int>(r.width()) - 72));
    p.setFont(t.digits(10));
    p.setPen(t.mute);
    p.drawText(QRectF(r.right() - 60, r.top() + 6, 50, 16), Qt::AlignRight | Qt::AlignVCenter, QString("%1 s").arg(sample_->seconds(), 0, 'f', 2));
    const QRectF w(r.left() + 10, r.top() + 26, r.width() - 20, 34);
    const auto n = sample_->left.size();
    const int bars = static_cast<int>(w.width() / 2);
    p.setPen(Qt::NoPen);
    p.setBrush(t.accent);
    for (int i = 0; i < bars; ++i) {
        const auto a = n * static_cast<std::size_t>(i) / static_cast<std::size_t>(bars), b = n * static_cast<std::size_t>(i + 1) / static_cast<std::size_t>(bars);
        float peak = 0;
        for (std::size_t k = a; k < b; k += std::max<std::size_t>(1, (b - a) / 64))
            peak = std::max(peak, std::abs(sample_->left[k]));
        const double h = std::max(1.0, static_cast<double>(peak) * w.height());
        p.drawRect(QRectF(w.left() + i * 2, w.center().y() - h / 2, 1.3, h));
    }
    p.setFont(t.ui(11));
    button(p, QRectF(r.left() + 10, r.bottom() - 29, 70, 21), "Preview", true, [this] { s_.node().preview(sample_); }, "Play again", ButtonLook::Chip);
    button(p, QRectF(r.left() + 86, r.bottom() - 29, 92, 21), "Add to rack", false, [this] { s_.addSampler(source_.toStdString()); }, {}, ButtonLook::Chip);
}

Browser::Browser(Studio& studio, QWidget* parent) : QWidget(parent), s_(studio)
{
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    panel_ = new Panel("Browser");
    box->addWidget(panel_);
    setMinimumWidth(210);

    auto* top = new QWidget;
    auto* tl = new QVBoxLayout(top);
    tl->setContentsMargins(10, 9, 10, 6);
    tl->setSpacing(8);
    search_ = new QLineEdit;
    search_->setPlaceholderText("Search");
    search_->setFocusPolicy(Qt::ClickFocus);
    search_->setClearButtonEnabled(true);
    tl->addWidget(search_);
    auto* tabs = new QHBoxLayout;
    tabs->setSpacing(5);
    auto* group = new QButtonGroup(this);
    for (const auto& [name, tab] : {std::pair{"Sounds", Tab::Sounds}, std::pair{"Plugins", Tab::Plugins}, std::pair{"Presets", Tab::Presets}}) {
        auto* b = new QPushButton(name);
        b->setObjectName("chip");
        b->setCheckable(true);
        b->setChecked(tab == tab_);
        b->setFocusPolicy(Qt::NoFocus);
        group->addButton(b);
        tabs->addWidget(b);
        connect(b, &QPushButton::clicked, this, [this, tab = tab] {
            tab_ = tab;
            search_->clear();
            fill();
        });
    }
    tabs->addStretch(1);
    tl->addLayout(tabs);
    panel_->setContent(top, 0);

    tree_ = new BrowserTree;
    tree_->setHeaderHidden(true);
    tree_->setIndentation(14);
    tree_->setDragDropMode(QAbstractItemView::DragOnly);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    tree_->setFocusPolicy(Qt::ClickFocus);
    tree_->setTextElideMode(Qt::ElideMiddle);
    panel_->setContent(tree_, 1);
    preview_ = new PreviewStrip(s_);
    panel_->setContent(preview_, 0);
    action_ = panel_->addChip("Add folder");

    connect(search_, &QLineEdit::textChanged, this, &Browser::fill);
    connect(tree_, &QTreeWidget::itemExpanded, this, &Browser::expandFolder);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* i) { activate(i); });
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* i) {
        if (i && i->data(0, kKind).toInt() == Sound)
            preview_->show(i->data(0, kData).toString());
    });
    connect(tree_, &QTreeWidget::customContextMenuRequested, this, &Browser::menu);
    connect(action_, &QPushButton::clicked, this, [this] {
        if (tab_ == Tab::Sounds)
            addFolder();
        else
            s_.scanPlugins(true);
    });
    connect(&s_, &Studio::pluginsChanged, this, [this] {
        if (tab_ == Tab::Plugins)
            fill();
    });
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, &Browser::fill);
    fill();
}

void Browser::addFolder()
{
    const auto dir = QFileDialog::getExistingDirectory(this, "Add a folder with samples", QDir::homePath());
    if (dir.isEmpty())
        return;
    auto dirs = QSettings().value("sampleFolders").toStringList();
    if (!dirs.contains(dir))
        dirs << dir;
    QSettings().setValue("sampleFolders", dirs);
    fill();
}

void Browser::fill()
{
    tree_->clear();
    preview_->setVisible(tab_ == Tab::Sounds);
    action_->setVisible(tab_ != Tab::Presets);
    action_->setEnabled(tab_ != Tab::Plugins || !s_.scanning());
    action_->setText(tab_ == Tab::Sounds ? "Add folder" : s_.scanning() ? "Scanning…" : "Rescan");
    switch (tab_) {
    case Tab::Sounds: fillSounds(); break;
    case Tab::Plugins: fillPlugins(); break;
    case Tab::Presets: fillPresets(); break;
    }
}

void Browser::fillSounds()
{
    const auto query = search_->text().trimmed();
    const auto wanted = [&](const QString& name) { return query.isEmpty() || name.contains(query, Qt::CaseInsensitive); };
    QMap<QString, QTreeWidgetItem*> groups;
    for (const auto& b : studio::SampleBank::builtins()) {
        const auto name = QString::fromUtf8(b.name.data(), static_cast<int>(b.name.size()));
        const auto group = QString::fromUtf8(b.group.data(), static_cast<int>(b.group.size()));
        if (!wanted(name))
            continue;
        auto*& g = groups[group];
        if (!g) {
            g = item(group, Group);
            tree_->addTopLevelItem(g);
        }
        g->addChild(item(name, Sound, QString::fromUtf8(b.uri.data(), static_cast<int>(b.uri.size()))));
    }
    auto* synths = item("Instruments", Group);
    for (const auto& [name, uri] : {std::pair{"808 bass", "freestudio:808"}, std::pair{"Pluck synth", "freestudio:pluck"}})
        if (wanted(name))
            synths->addChild(item(name, Synth, uri));
    if (synths->childCount() > 0)
        tree_->addTopLevelItem(synths);
    else
        delete synths;
    for (int i = 0; i < tree_->topLevelItemCount(); ++i)
        tree_->topLevelItem(i)->setExpanded(true);

    for (const auto& dir : QSettings().value("sampleFolders").toStringList()) {
        auto* f = item(QFileInfo(dir).fileName(), Folder, dir);
        f->setToolTip(0, dir);
        if (query.isEmpty()) {
            f->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
            tree_->addTopLevelItem(f);
            continue;
        }
        QDirIterator it(dir, {"*.wav", "*.WAV"}, QDir::Files, QDirIterator::Subdirectories);
        for (int seen = 0; it.hasNext() && seen < 20000 && f->childCount() < 300; ++seen) {
            it.next();
            if (wanted(it.fileName()))
                f->addChild(item(it.fileName(), Sound, it.filePath()));
        }
        if (f->childCount() > 0) {
            tree_->addTopLevelItem(f);
            f->setExpanded(true);
        } else {
            delete f;
        }
    }
}

void Browser::expandFolder(QTreeWidgetItem* f)
{
    if (f->data(0, kKind).toInt() != Folder || f->childCount() > 0)
        return;
    const QDir dir(f->data(0, kData).toString());
    for (const auto& sub : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase)) {
        auto* i = item(sub.fileName(), Folder, sub.filePath());
        i->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        f->addChild(i);
    }
    for (const auto& file : dir.entryInfoList({"*.wav", "*.WAV"}, QDir::Files, QDir::Name | QDir::IgnoreCase))
        f->addChild(item(file.completeBaseName(), Sound, file.filePath()));
    if (f->childCount() == 0)
        f->addChild(item("No WAV files here", Group));
}

void Browser::fillPlugins()
{
    plugins::BrowserQuery q;
    q.text = search_->text().toStdString();
    auto* instruments = item("Instruments", Group);
    auto* effects = item("Effects", Group);
    tree_->addTopLevelItem(instruments);
    tree_->addTopLevelItem(effects);
    for (const auto* p : s_.registry().search(q)) {
        if (p->format == plugins::PluginFormat::Vst3)
            continue;   // found by the scanner, but there is no VST3 host yet
        const auto format = p->format == plugins::PluginFormat::Clap ? "CLAP" : "LV2";
        auto* i = item(QString("%1%2  ·  %3").arg(s_.registry().isFavorite(p->key()) ? "★ " : "", qs(p->name), format), Plugin, qs(p->key()));
        i->setToolTip(0, qs(p->vendor.empty() ? p->category : p->vendor + ", " + p->category));
        (p->kind == plugins::PluginKind::Instrument ? instruments : effects)->addChild(i);
    }
    for (auto* g : {instruments, effects}) {
        if (g->childCount() == 0)
            g->addChild(item(s_.scanning() ? "Scanning…" : "None found", Group));
        g->setExpanded(true);
    }
}

void Browser::fillPresets()
{
    auto* g = item("Guitar rigs and amps", Group);
    tree_->addTopLevelItem(g);
    for (const auto& b : rig::builtinPresets()) {
        const auto preset = rig::fromJson(b.json);
        const auto name = preset ? qs(preset->name) : QString();
        if (preset && (search_->text().isEmpty() || name.contains(search_->text(), Qt::CaseInsensitive))) {
            auto* i = item(name, Preset, QString::fromUtf8(b.json.data(), static_cast<int>(b.json.size())));
            i->setToolTip(0, "Double-click to load it on the selected mixer insert");
            g->addChild(i);
        }
    }
    g->setExpanded(true);
}

void Browser::activate(QTreeWidgetItem* i)
{
    const auto data = i->data(0, kData).toString();
    switch (i->data(0, kKind).toInt()) {
    case Sound: s_.addSampler(data.toStdString()); break;
    case Synth: s_.addSynth(data.toStdString()); break;
    case Plugin:
        if (const auto* info = s_.registry().find(data.toStdString())) {
            const auto copy = *info;
            if (copy.kind == plugins::PluginKind::Instrument)
                s_.addPluginChannel(copy);
            else
                s_.addPluginEffect(copy);
        }
        break;
    case Preset:
        if (const auto preset = rig::fromJson(data.toStdString()))
            s_.editRig(s_.insert(), "Load " + i->text(0), [&](rig::Pedalboard& b) { (void)rig::apply(*preset, b); });
        break;
    default: break;
    }
}

void Browser::menu(const QPoint& pos)
{
    auto* i = tree_->itemAt(pos);
    if (!i)
        return;
    const auto data = i->data(0, kData).toString();
    QMenu m(this);
    switch (i->data(0, kKind).toInt()) {
    case Sound:
        m.addAction("Add to rack", this, [this, data] { s_.addSampler(data.toStdString()); });
        m.addAction("Replace the selected channel's sound", this, [this, data] { s_.replaceSample(s_.channelIndex(), data.toStdString()); });
        m.addAction("Load on the scratch deck", this, [this, data] {
            if (auto smp = s_.bank().get(data.toStdString()))
                s_.node().deck.load(std::move(smp));
            Q_EMIT s_.message("Loaded on the deck: " + qs(studio::sampleDisplayName(data.toStdString())));
        });
        break;
    case Plugin: {
        const auto key = data.toStdString();
        m.addAction("Add as channel", this, [this, key] { if (const auto* p = s_.registry().find(key)) s_.addPluginChannel(plugins::PluginInfo(*p)); });
        m.addAction("Add to the selected insert", this, [this, key] { if (const auto* p = s_.registry().find(key)) s_.addPluginEffect(plugins::PluginInfo(*p)); });
        const bool fav = s_.registry().isFavorite(key);
        m.addAction(fav ? "Remove from favourites" : "Add to favourites", this, [this, key, fav] {
            s_.registry().setFavorite(key, !fav);
            s_.saveRegistryChoices();
            fill();
        });
        break;
    }
    case Folder:
        if (!i->parent())
            m.addAction("Remove folder from the browser", this, [this, data] {
                auto dirs = QSettings().value("sampleFolders").toStringList();
                dirs.removeAll(data);
                QSettings().setValue("sampleFolders", dirs);
                fill();
            });
        break;
    default: break;
    }
    if (!m.isEmpty())
        m.exec(tree_->viewport()->mapToGlobal(pos));
}

} // namespace freestudio::app
