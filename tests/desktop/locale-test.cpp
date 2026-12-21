// Headless tests for desktop UI locale resolution (see locale.hpp).
// Covers automatic system-locale selection for all 16 shipped languages,
// regional-variant fallback to the base language, and English fallback for
// unsupported locales. Also verifies that a compiled non-English catalog
// translates representative strings and that an untranslated key falls back
// to the English source text.
// Usage: locale-test [translations-dir]
#include "locale.hpp"
#include <QCoreApplication>
#include <QTranslator>
#include <iostream>

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}
static void eq(const QString &got, const QString &want, const char *what) {
    if (got != want)
        std::cerr << "  got \"" << got.toStdString() << "\" want \"" << want.toStdString() << "\"\n";
    check(got == want, what);
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList supported{QStringLiteral("en"), QStringLiteral("fr"), QStringLiteral("de"),
        QStringLiteral("es"), QStringLiteral("it"), QStringLiteral("pt"), QStringLiteral("ru"),
        QStringLiteral("tr"), QStringLiteral("ar"), QStringLiteral("hi"), QStringLiteral("zh"),
        QStringLiteral("ja"), QStringLiteral("ko"), QStringLiteral("id"), QStringLiteral("th"),
        QStringLiteral("vi")};
    using voracle::locale::resolve;

    eq(resolve(QStringLiteral("fr_FR"), supported), QStringLiteral("fr"), "fr_FR -> fr");
    eq(resolve(QStringLiteral("fr_CA"), supported), QStringLiteral("fr"), "fr_CA regional variant -> fr");
    eq(resolve(QStringLiteral("fr_BE"), supported), QStringLiteral("fr"), "fr_BE regional variant -> fr");
    eq(resolve(QStringLiteral("fr"), supported), QStringLiteral("fr"), "bare fr -> fr");
    eq(resolve(QStringLiteral("fr-FR"), supported), QStringLiteral("fr"), "hyphenated fr-FR -> fr");
    eq(resolve(QStringLiteral("FR_ca"), supported), QStringLiteral("fr"), "mixed case FR_ca -> fr");
    eq(resolve(QStringLiteral("fr_FR.UTF-8"), supported), QStringLiteral("fr"), "fr_FR.UTF-8 codeset -> fr");
    eq(resolve(QStringLiteral("en_US"), supported), QStringLiteral("en"), "en_US -> en");
    eq(resolve(QStringLiteral("en_GB"), supported), QStringLiteral("en"), "en_GB variant -> en");
    eq(resolve(QStringLiteral("de_DE"), supported), QStringLiteral("de"), "de_DE -> de");
    eq(resolve(QStringLiteral("de_AT"), supported), QStringLiteral("de"), "de_AT regional variant -> de");
    eq(resolve(QStringLiteral("es_ES"), supported), QStringLiteral("es"), "es_ES -> es");
    eq(resolve(QStringLiteral("es_419"), supported), QStringLiteral("es"), "es_419 regional variant -> es");
    eq(resolve(QStringLiteral("pt_BR"), supported), QStringLiteral("pt"), "pt_BR regional variant -> pt");
    eq(resolve(QStringLiteral("pt_PT"), supported), QStringLiteral("pt"), "pt_PT -> pt");
    eq(resolve(QStringLiteral("ru_RU"), supported), QStringLiteral("ru"), "ru_RU -> ru");
    eq(resolve(QStringLiteral("tr_TR"), supported), QStringLiteral("tr"), "tr_TR -> tr");
    eq(resolve(QStringLiteral("ar_EG"), supported), QStringLiteral("ar"), "ar_EG regional variant -> ar (RTL)");
    eq(resolve(QStringLiteral("ar_SA"), supported), QStringLiteral("ar"), "ar_SA -> ar");
    eq(resolve(QStringLiteral("hi_IN"), supported), QStringLiteral("hi"), "hi_IN -> hi");
    eq(resolve(QStringLiteral("zh_CN"), supported), QStringLiteral("zh"), "zh_CN -> zh");
    eq(resolve(QStringLiteral("zh_TW"), supported), QStringLiteral("zh"), "zh_TW regional variant -> zh");
    eq(resolve(QStringLiteral("zh_HK"), supported), QStringLiteral("zh"), "zh_HK regional variant -> zh");
    eq(resolve(QStringLiteral("ja_JP"), supported), QStringLiteral("ja"), "ja_JP -> ja");
    eq(resolve(QStringLiteral("ko_KR"), supported), QStringLiteral("ko"), "ko_KR -> ko");
    eq(resolve(QStringLiteral("id_ID"), supported), QStringLiteral("id"), "id_ID -> id");
    eq(resolve(QStringLiteral("th_TH"), supported), QStringLiteral("th"), "th_TH -> th");
    eq(resolve(QStringLiteral("vi_VN"), supported), QStringLiteral("vi"), "vi_VN -> vi");
    eq(resolve(QStringLiteral("it_IT"), supported), QStringLiteral("it"), "it_IT -> it");
    eq(resolve(QStringLiteral("nl_NL"), supported), QStringLiteral("en"), "unsupported nl_NL -> en fallback");
    eq(resolve(QStringLiteral("sv_SE"), supported), QStringLiteral("en"), "unsupported sv_SE -> en fallback");
    eq(resolve(QStringLiteral("pl_PL"), supported), QStringLiteral("en"), "unsupported pl_PL -> en fallback");
    eq(resolve(QStringLiteral("C"), supported), QStringLiteral("en"), "POSIX C locale -> en fallback");
    eq(resolve(QStringLiteral("POSIX"), supported), QStringLiteral("en"), "POSIX locale -> en fallback");
    eq(resolve(QString(), supported), QStringLiteral("en"), "empty locale -> en fallback");
    eq(resolve(QStringLiteral("en"), supported), QStringLiteral("en"), "bare en -> en");
    // Extensibility: a newly supported language needs no code change.
    eq(resolve(QStringLiteral("nl_BE"), {QStringLiteral("en"), QStringLiteral("nl")}),
       QStringLiteral("nl"), "newly supported nl_BE -> nl");

    // Catalog behavior when a translations directory is provided: French
    // translates known strings; unknown keys keep the English source text.
    if (argc > 1) {
        QTranslator fr;
        check(fr.load(QStringLiteral("voracle_fr"), QString::fromLocal8Bit(argv[1])),
              "french catalog loads");
        const QString translated =
            fr.translate("Window", "Virtual microphone");
        check(translated.contains(QStringLiteral("Microphone")) &&
                  translated != QStringLiteral("Virtual microphone"),
              "french catalog translates Window strings");
        // QTranslator::translate() itself returns empty for a missing key;
        // the user-visible English fallback happens through
        // QCoreApplication::translate() (i.e. tr()), which returns the
        // source string when no translation is found. Test that real path.
        app.installTranslator(&fr);
        check(QCoreApplication::translate("Window", "not a real key xyz") ==
                  QStringLiteral("not a real key xyz"),
              "missing french key falls back to english source via tr()");
        check(QCoreApplication::translate("Window", "Virtual microphone") ==
                  QStringLiteral("Microphone virtuel"),
              "installed french catalog applies through tr()");
        app.removeTranslator(&fr);
    }

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
