#pragma once
// UI language selection for the Qt desktop build.
//
// The language is chosen automatically from the system locale
// (QLocale::system(), i.e. the OS language on Windows and LC_* on Linux):
// an exact match wins, otherwise the bare language (fr_CA -> fr), otherwise
// English. Adding a language means shipping a voracle_<lang>.qm catalog and
// listing <lang> in the supported set in main(); missing keys inside a
// catalog fall back to the English source string by Qt's own rules, and a
// missing catalog falls back to English here as well.
#include <QString>
#include <QStringList>

namespace voracle::locale {

// Normalizes "fr-CA", "fr_CA.UTF-8" or "FR_ca" style names to "fr_CA"
// (language lower-case, region upper-case). "" / "C" / "POSIX" stay as-is
// markers of "no usable locale" and resolve to English below.
inline QString normalize(QString name) {
    name = name.trimmed().replace(QLatin1Char('-'), QLatin1Char('_'));
    const int dot = name.indexOf(QLatin1Char('.'));
    if (dot >= 0) name = name.left(dot);
    const int at = name.indexOf(QLatin1Char('@'));
    if (at >= 0) name = name.left(at);
    const QStringList parts = name.split(QLatin1Char('_'));
    if (parts.isEmpty() || parts.first().isEmpty()) return {};
    QString out = parts.first().toLower();
    if (parts.size() > 1 && !parts.at(1).isEmpty())
        out += QLatin1Char('_') + parts.at(1).toUpper();
    return out;
}

// Picks the UI language for a system locale name. Regional variants of a
// supported language (fr_CA, en_GB, ...) resolve to that language; anything
// unsupported resolves to English, which is also the fallback when the
// locale name is empty or the POSIX "C" locale.
inline QString resolve(const QString &systemName, const QStringList &supported) {
    const QString name = normalize(systemName);
    if (name.isEmpty() || name == QLatin1String("C") || name == QLatin1String("POSIX"))
        return QStringLiteral("en");
    if (supported.contains(name)) return name;
    const QString language = name.split(QLatin1Char('_')).first();
    if (supported.contains(language)) return language;
    return QStringLiteral("en");
}

}  // namespace voracle::locale
