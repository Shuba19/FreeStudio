#include "Theme.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <array>

namespace freestudio::app {

namespace {

struct Token {
    const char* key;
    QColor Theme::*field;
    const char* fallback;   // so a missing or broken theme file still gives a readable window
};
constexpr std::array kTokens{
    Token{"bg0", &Theme::bg0, "#0b0d12"},         Token{"bg1", &Theme::bg1, "#12151d"},
    Token{"bg2", &Theme::bg2, "#181c27"},         Token{"bg3", &Theme::bg3, "#1f2432"},
    Token{"line", &Theme::line, "#272d3e"},       Token{"line2", &Theme::line2, "#323a50"},
    Token{"text", &Theme::text, "#e7eaf3"},       Token{"mute", &Theme::mute, "#8b93a9"},
    Token{"dim", &Theme::dim, "#6c7590"},         Token{"accent", &Theme::accent, "#3ee6b8"},
    Token{"accent2", &Theme::accent2, "#ff5fa2"}, Token{"gold", &Theme::gold, "#ffc861"},
    Token{"step", &Theme::step, "#232a3a"},       Token{"stepLine", &Theme::stepLine, "#2c3447"},
    Token{"lcd", &Theme::lcd, "#07090d"},         Token{"keyWhite", &Theme::keyWhite, "#d9dde6"},
    Token{"keyBlack", &Theme::keyBlack, "#161a24"},
};

QStringList searchFolders()
{
    // The user's folder wins, then an installed copy next to the program, then the source tree.
    return {ThemeManager::userFolder(), QCoreApplication::applicationDirPath() + "/../share/freestudio/themes",
            QStringLiteral(FREESTUDIO_THEME_DIR)};
}

QString themeFile(const QString& id)
{
    for (const auto& dir : searchFolders()) {
        const QString path = dir + "/" + id + "/theme.json";
        if (QFile::exists(path))
            return path;
    }
    return {};
}

QJsonObject readJson(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 1024 * 1024)
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

} // namespace

QColor withAlpha(QColor c, double alpha)
{
    c.setAlphaF(static_cast<float>(alpha));
    return c;
}

QColor mix(const QColor& a, const QColor& b, double t)
{
    const auto f = [t](int x, int y) { return static_cast<int>(x + (y - x) * t); };
    return {f(a.red(), b.red()), f(a.green(), b.green()), f(a.blue(), b.blue())};
}

QColor rgb(unsigned value) { return QColor::fromRgb(0xFF000000u | value); }

QFont Theme::ui(double size, int weight) const
{
    QFont f;
    f.setFamilies({font, "Inter", "Ubuntu", "Noto Sans", "DejaVu Sans"});
    f.setPixelSize(std::max(7, qRound((size > 0 ? size : 12.0) * fontSize / 12.0)));
    f.setWeight(static_cast<QFont::Weight>(weight));
    return f;
}

QFont Theme::digits(double size) const
{
    QFont f;
    f.setFamilies({mono, "JetBrains Mono", "Ubuntu Mono", "DejaVu Sans Mono"});
    f.setStyleHint(QFont::Monospace);
    f.setPixelSize(std::max(7, qRound((size > 0 ? size : 12.0) * fontSize / 12.0)));
    return f;
}

QString ThemeManager::userFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/freestudio/themes";
}

ThemeManager& ThemeManager::instance()
{
    static ThemeManager m;
    return m;
}

ThemeManager::ThemeManager()
{
    id_ = QSettings().value("theme", "default").toString();
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, [this] {
        QTimer::singleShot(80, this, [this] { apply(); });   // editors often replace the file in two steps
    });
    apply();
}

QList<ThemeManager::Entry> ThemeManager::available() const
{
    QList<Entry> out;
    for (const auto& dir : searchFolders())
        for (const auto& sub : QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QString path = dir + "/" + sub + "/theme.json";
            const auto json = readJson(path);
            if (json["format"].toString() != "freestudio-theme" ||
                std::any_of(out.begin(), out.end(), [&](const Entry& e) { return e.id == sub; }))
                continue;
            out.push_back({sub, json["name"].toString(sub), path});
        }
    return out;
}

void ThemeManager::use(const QString& id)
{
    id_ = id;
    QSettings().setValue("theme", id);
    apply();
}

bool ThemeManager::loadInto(Theme& t, const QString& id, int depth) const
{
    const auto json = readJson(themeFile(id));
    if (json["format"].toString() != "freestudio-theme")
        return false;
    if (const auto base = json["base"].toString(); !base.isEmpty() && base != id && depth < 4)
        loadInto(t, base, depth + 1);
    t.id = id;
    t.name = json["name"].toString(id);
    t.font = json["font"].toString(t.font);
    t.mono = json["monoFont"].toString(t.mono);
    t.fontSize = std::clamp(json["fontSize"].toDouble(t.fontSize), 9.0, 18.0);
    t.radius = std::clamp(json["radius"].toDouble(t.radius), 0.0, 20.0);
    const auto colors = json["colors"].toObject();
    for (const auto& k : kTokens)
        if (const QColor c(colors[QLatin1String(k.key)].toString()); c.isValid())
            t.*k.field = c;
    return true;
}

void ThemeManager::apply()
{
    Theme t;
    for (const auto& k : kTokens)
        t.*k.field = QColor(k.fallback);
    if (!loadInto(t, id_, 0))
        loadInto(t, "default", 0);
    theme_ = t;
    if (const auto files = watcher_.files(); !files.isEmpty())
        watcher_.removePaths(files);
    if (const auto path = themeFile(id_); !path.isEmpty())
        watcher_.addPath(path);

    QPalette pal;
    pal.setColor(QPalette::Window, t.bg1);
    pal.setColor(QPalette::Base, t.bg0);
    pal.setColor(QPalette::AlternateBase, t.bg2);
    pal.setColor(QPalette::Button, t.bg3);
    pal.setColor(QPalette::WindowText, t.text);
    pal.setColor(QPalette::Text, t.text);
    pal.setColor(QPalette::ButtonText, t.text);
    pal.setColor(QPalette::ToolTipBase, t.bg3);
    pal.setColor(QPalette::ToolTipText, t.text);
    pal.setColor(QPalette::PlaceholderText, t.dim);
    pal.setColor(QPalette::Highlight, t.accent);
    pal.setColor(QPalette::HighlightedText, t.bg0);
    pal.setColor(QPalette::Link, t.accent);
    for (const auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
        pal.setColor(QPalette::Disabled, role, t.dim);
    QApplication::setPalette(pal);
    QApplication::setFont(t.ui());

    const auto c = [](const QColor& x) { return x.name(); };
    const auto a = [](const QColor& x, double alpha) {
        return QString("rgba(%1,%2,%3,%4)").arg(x.red()).arg(x.green()).arg(x.blue()).arg(alpha);
    };
    QString css = R"(
QMainWindow, #root { background: @bg0; }
QToolTip { background: @bg3; color: @text; border: 1px solid @line2; padding: 4px 7px; }
QMenuBar { background: transparent; color: @mute; }
QMenuBar::item { padding: 5px 7px; border-radius: 6px; background: transparent; }
QMenuBar::item:selected { background: @bg3; color: @text; }
QMenu { background: @bg2; border: 1px solid @line2; padding: 5px; }
QMenu::item { padding: 5px 24px 5px 12px; border-radius: 5px; color: @text; }
QMenu::item:selected { background: @accSoft; }
QMenu::item:disabled { color: @dim; }
QMenu::separator { height: 1px; background: @line; margin: 5px 6px; }
QPushButton { background: @bg3; color: @text; border: 1px solid @line2; border-radius: 7px; padding: 5px 13px; }
QPushButton:hover { border-color: @accent; }
QPushButton:default { background: @accent; color: @bg0; border-color: @accent; font-weight: 600; }
QPushButton:disabled { color: @dim; }
QPushButton#chip { background: @bg3; color: @mute; border: 1px solid @line2; border-radius: 10px; padding: 2px 9px; }
QPushButton#chip:hover { color: @text; border-color: @mute; }
QPushButton#chip:checked { background: @accent; color: @bg0; border-color: @accent; font-weight: 600; }
QPushButton#chip::menu-indicator { width: 0; }
QPushButton#pink { background: @acc2Soft; color: @text; border: 1px solid @acc2Line; border-radius: 10px; padding: 2px 9px; }
QPushButton#pink:hover { background: @acc2Line; }
QPushButton#pink::menu-indicator { width: 0; }
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { background: @bg0; color: @text; border: 1px solid @line2; border-radius: 7px; padding: 5px 8px; selection-background-color: @accent; selection-color: @bg0; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: @accent; }
QComboBox::drop-down { border: none; width: 20px; }
QComboBox QAbstractItemView { background: @bg2; border: 1px solid @line2; selection-background-color: @accSoft; selection-color: @text; }
QTreeView, QListView { background: transparent; border: none; color: @mute; outline: none; }
QTreeView::item { height: 24px; border-radius: 6px; }
QTreeView::item:hover { background: @bg3; }
QTreeView::item:selected { background: @accSoft; color: @text; }
QTreeView::branch { background: transparent; }
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle { background: @line2; border-radius: 3px; margin: 2px; min-height: 26px; min-width: 26px; }
QScrollBar::handle:hover { background: @dim; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QSplitter::handle { background: transparent; }
QSplitter::handle:hover { background: @accSoft; }
QDialog, QMessageBox { background: @bg1; }
QSlider::groove:horizontal { height: 4px; background: @bg0; border-radius: 2px; }
QSlider::sub-page:horizontal { background: @accent; border-radius: 2px; }
QSlider::handle:horizontal { width: 14px; margin: -5px 0; border-radius: 7px; background: @text; }
QCheckBox { spacing: 7px; }
QProgressBar { background: @bg0; border: 1px solid @line; border-radius: 6px; text-align: center; }
QProgressBar::chunk { background: @accent; border-radius: 5px; }
)";
    const QList<std::pair<QString, QString>> vars{
        {"@accSoft", a(t.accent, 0.16)}, {"@acc2Soft", a(t.accent2, 0.18)}, {"@acc2Line", a(t.accent2, 0.5)},
        {"@accent", c(t.accent)}, {"@line2", c(t.line2)}, {"@line", c(t.line)}, {"@text", c(t.text)}, {"@mute", c(t.mute)},
        {"@dim", c(t.dim)}, {"@bg0", c(t.bg0)}, {"@bg1", c(t.bg1)}, {"@bg2", c(t.bg2)}, {"@bg3", c(t.bg3)}};
    for (const auto& [k, v] : vars)
        css.replace(k, v);
    qApp->setStyleSheet(css);
    Q_EMIT changed();
}

} // namespace freestudio::app
