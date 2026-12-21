#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QFont>
#include <QObject>
#include <QString>
#include <QStringList>

namespace freestudio::app {

/// Design tokens. Every widget paints with these, so a theme.json restyles the whole window.
struct Theme {
    QString id, name;
    QString font = "Inter", mono = "JetBrains Mono";
    double fontSize = 12.0;
    double radius = 10.0;
    QColor bg0, bg1, bg2, bg3, line, line2, text, mute, dim, accent, accent2, gold, step, stepLine, lcd, keyWhite, keyBlack;

    [[nodiscard]] QFont ui(double size = 0.0, int weight = QFont::Normal) const;
    [[nodiscard]] QFont digits(double size = 0.0) const;
};

/// Loads themes from assets/themes and ~/.config/freestudio/themes (one folder with a theme.json
/// each). A theme lists only what it changes; the rest comes from its base. Files are watched, so
/// saving a theme.json restyles the running app.
class ThemeManager final : public QObject {
    Q_OBJECT
public:
    static ThemeManager& instance();

    [[nodiscard]] const Theme& current() const { return theme_; }
    struct Entry {
        QString id, name, path;
    };
    [[nodiscard]] QList<Entry> available() const;
    void use(const QString& id);
    [[nodiscard]] static QString userFolder();

Q_SIGNALS:
    void changed();

private:
    ThemeManager();
    void apply();
    bool loadInto(Theme& t, const QString& id, int depth) const;

    Theme theme_;
    QString id_ = "default";
    QFileSystemWatcher watcher_;
};

inline const Theme& theme() { return ThemeManager::instance().current(); }

[[nodiscard]] QColor withAlpha(QColor c, double alpha);
[[nodiscard]] QColor mix(const QColor& a, const QColor& b, double t);
[[nodiscard]] QColor rgb(unsigned value);

} // namespace freestudio::app
