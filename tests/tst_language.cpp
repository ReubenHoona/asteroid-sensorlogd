/*
 * Copyright (C) 2026 eos
 * This file is part of sensorlogd, a sensor logger for the AsteroidOS smartwatch OS.
 *
 * sensorlogd is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.
 * sensorlogd is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * R6 K-05: the Health notifications' language (daemon/healthLanguage.h). Without a catalogue the code's English
 * shows (with its plural), never the id; localed's Locale makes a language the daemon's, its catalogue replaces the
 * one before, a region without a catalogue reads its language's (de_AT: de_DE); the daemon's German and Russian
 * catalogues (i18n/) give stock's texts and Russian's three plural forms. The catalogue cases need TST_I18N_DIR
 * (made with lrelease: tests/CMakeLists.txt). No bus needed: localed's signal is handed to the slot.
 * R14 N-10: the values in the texts (numbers, times, a plural's count) as stock writes them in the language.
 */

#include <QtTest>
#include <QCoreApplication>
#include <QLocale>
#include <QTime>

#include "../daemon/healthLanguage.h"

using HealthText::text;
using HealthText::textN;

class TstLanguage : public QObject
{
    Q_OBJECT

    static void say(HealthLanguage &l, const char *lang)
    {
        l.propertiesChanged(QStringLiteral("org.freedesktop.locale1"),
                            { { QStringLiteral("Locale"), QStringList{ QStringLiteral("LANG=") + QLatin1String(lang) } } },
                            {});
    }

private slots:
    void initTestCase()
    {
        qputenv("LANG", "en_GB.utf8");
        QLocale::setDefault(QLocale(QStringLiteral("en_GB")));
    }

    void englishWithoutCatalogue()
    {
        QCOMPARE(text("id-tst-none", "Plain English"), QStringLiteral("Plain English"));
        QCOMPARE(text("id-tst-none", "Good morning! Here’s how"), QString::fromUtf8("Good morning! Here’s how"));
        QCOMPARE(textN("id-tst-none-n", 1, "%n step left", "%n steps left"), QStringLiteral("1 step left"));
        QCOMPARE(textN("id-tst-none-n", 0, "%n step left", "%n steps left"), QStringLiteral("0 steps left"));
        QCOMPARE(textN("id-tst-none-n", 150, "%n step left", "%n steps left"), QStringLiteral("150 steps left"));
    }

    void langOf()
    {
        QCOMPARE(HealthLanguage::langOf({ QStringLiteral("LANG=fr_FR.utf8") }), QStringLiteral("fr_FR.utf8"));
        QCOMPARE(HealthLanguage::langOf({ QStringLiteral("LC_TIME=en_GB.utf8"), QStringLiteral("LANG=de_DE.utf8") }),
                 QStringLiteral("de_DE.utf8"));
        QCOMPARE(HealthLanguage::langOf({ QStringLiteral("LC_TIME=en_GB.utf8") }), QString());
        QCOMPARE(HealthLanguage::langOf({}), QString());
    }

    void followsTheLanguage()
    {
#ifndef TST_I18N_DIR
        QSKIP("no lrelease: catalogue cases not built");
#else
        HealthLanguage language(QStringLiteral("tst-health"), QStringLiteral(TST_I18N_DIR));
        QCOMPARE(language.language(), QStringLiteral("en_GB.utf8"));
        QVERIFY(language.install()); // en_GB: its catalogue (id-tst-colour only), Hello is the code's English
        QCOMPARE(text("id-tst-hello", "Hello"), QStringLiteral("Hello"));
        QSignalSpy changed(&language, &HealthLanguage::languageChanged);

        // another interface or another property: nothing
        language.propertiesChanged(QStringLiteral("org.freedesktop.timedate1"),
                                   { { QStringLiteral("Locale"), QStringList{ QStringLiteral("LANG=fr_FR.utf8") } } }, {});
        language.propertiesChanged(QStringLiteral("org.freedesktop.locale1"),
                                   { { QStringLiteral("X11Layout"), QStringLiteral("us") } }, {});
        QCOMPARE(changed.count(), 0);

        say(language, "de_DE.utf8");
        QCOMPARE(changed.count(), 1);
        QCOMPARE(language.language(), QStringLiteral("de_DE.utf8"));
        QCOMPARE(qgetenv("LANG"), QByteArray("de_DE.utf8"));
        QCOMPARE(QLocale().name(), QStringLiteral("de_DE"));
        QCOMPARE(text("id-tst-hello", "Hello"), QStringLiteral("Hallo"));
        QCOMPARE(textN("id-tst-steps", 1, "%n step", "%n steps"), QStringLiteral("1 Schritt"));
        QCOMPARE(textN("id-tst-steps", 5, "%n step", "%n steps"), QStringLiteral("5 Schritte"));
        // an id the language lacks: English
        QCOMPARE(text("id-tst-only-english", "Only English"), QStringLiteral("Only English"));

        // the same again: nothing to do
        QVERIFY(!language.apply(QStringLiteral("de_DE.utf8")));
        QVERIFY(!language.apply(QString()));
        QCOMPARE(changed.count(), 1);

        // the new language's catalogue replaces the old one
        say(language, "fr_FR.utf8");
        QCOMPARE(text("id-tst-hello", "Hello"), QStringLiteral("Bonjour"));
        QCOMPARE(textN("id-tst-steps", 0, "%n step", "%n steps"), QStringLiteral("0 pas"));
        // the phone's region without a catalogue: the language's (R5 C-04)
        QCOMPARE(HealthLanguage::nearest(QStringLiteral("tst-health"), QStringLiteral(TST_I18N_DIR),
                                         QLocale(QStringLiteral("de_AT"))),
                 QStringLiteral(TST_I18N_DIR "/tst-health.de_DE.qm"));
        say(language, "de_AT.utf8");
        QCOMPARE(text("id-tst-hello", "Hello"), QStringLiteral("Hallo"));
        // a language without a catalogue: English again, not the last one's text
        say(language, "sw_KE.utf8");
        QCOMPARE(text("id-tst-hello", "Hello"), QStringLiteral("Hello"));
        say(language, "en_GB.utf8");
        QCOMPARE(text("id-tst-hello", "Hello"), QStringLiteral("Hello"));
        QCOMPARE(changed.count(), 5);
#endif
    }

    // R6 K-05: an English region of CLDR's en_001 without a catalogue of its own reads en_GB's (stock's
    // values-en-rGB); the US and its territories the code's English (the build's <name>.en.qm is never taken)
    void englishRegions()
    {
#ifndef TST_I18N_DIR
        QSKIP("no lrelease: catalogue cases not built");
#else
        HealthLanguage language(QStringLiteral("tst-health"), QStringLiteral(TST_I18N_DIR));
        for (const char *lang : { "en_NZ.utf8", "en_AU.utf8", "en_IE.utf8", "en_IN.utf8", "en_GB.utf8" }) {
            say(language, lang);
            QVERIFY2(text("id-tst-colour", "Color") == QStringLiteral("Colour"), lang);
            QCOMPARE(text("id-tst-hello", "Hello"), QStringLiteral("Hello"));
        }
        for (const char *lang : { "en_US.utf8", "en_PR.utf8" }) {
            say(language, lang);
            QVERIFY2(text("id-tst-colour", "Color") == QStringLiteral("Color"), lang);
        }
        say(language, "de_AT.utf8");
        QCOMPARE(text("id-tst-hello", "Hello"), QStringLiteral("Hallo"));
        QCOMPARE(text("id-tst-colour", "Color"), QStringLiteral("Color"));
        // the daemon's own: the phone's en-NZ reads its en_GB catalogue (stock's en-GB "Hourly activity")
        HealthLanguage daemon(QStringLiteral("sensorlogd"), QStringLiteral(TST_I18N_DIR));
        say(daemon, "en_NZ.utf8");
        QCOMPARE(text("id-health-hourly-activity", "Hourly Activity"), QStringLiteral("Hourly activity"));
        say(daemon, "en_US.utf8");
        QCOMPARE(text("id-health-hourly-activity", "Hourly Activity"), QStringLiteral("Hourly Activity"));
        QCOMPARE(textN("id-health-steps-left", 1, "%n step left\nthis hour", "%n steps left\nthis hour"),
                 QStringLiteral("1 step left\nthis hour"));
        say(daemon, "en_GB.utf8");
#endif
    }

    // the daemon's catalogues: stock's own texts
    void daemonCatalogues()
    {
#ifndef TST_I18N_DIR
        QSKIP("no lrelease: catalogue cases not built");
#else
        HealthLanguage language(QStringLiteral("sensorlogd"), QStringLiteral(TST_I18N_DIR));
        say(language, "de_DE.utf8");
        QCOMPARE(text("id-health-hr-high", "High heart rate"), QStringLiteral("Hohe Herzfrequenz"));
        QCOMPARE(text("id-health-goal-complete", "Goal complete!"), QStringLiteral("Ziel erreicht!"));
        QCOMPARE(text("id-health-hr-high-detail", "x").arg(120).arg(QStringLiteral("2:00 PM")).arg(QStringLiteral("2:10 PM")),
                 QString::fromUtf8("Deine Herzfrequenz ist auf über 120 bpm angestiegen, während du zwischen "
                                   "2:00 PM und 2:10 PM inaktiv warst."));
        QCOMPARE(textN("id-health-steps-left", 1, "%n step left\nthis hour", "%n steps left\nthis hour"),
                 QString::fromUtf8("Noch 1 Schritt\nin dieser Stunde"));
        QCOMPARE(textN("id-health-steps-left", 150, "%n step left\nthis hour", "%n steps left\nthis hour"),
                 QString::fromUtf8("Noch 150 Schritte\nin dieser Stunde"));
        // a text stock has no string for: the English
        QCOMPARE(text("id-health-activity-detected", "Activity detected"), QStringLiteral("Activity detected"));

        say(language, "ru_RU.utf8");
        QCOMPARE(text("id-health-hr-high", "High heart rate"), QString::fromUtf8("Учащенный пульс"));
        // Russian: one (1, 21), few (2-4), many (5-20)
        const char *one = "%n step left\nthis hour";
        const char *other = "%n steps left\nthis hour";
        QCOMPARE(textN("id-health-steps-left", 1, one, other), QString::fromUtf8("1 шаг до цели\nна час"));
        QCOMPARE(textN("id-health-steps-left", 3, one, other), QString::fromUtf8("3 шага до цели\nна час"));
        QCOMPARE(textN("id-health-steps-left", 11, one, other), QString::fromUtf8("11 шагов до цели\nна час"));
        QCOMPARE(textN("id-health-steps-left", 21, one, other), QString::fromUtf8("21 шаг до цели\nна час"));
        say(language, "en_GB.utf8");
        QCOMPARE(text("id-health-hr-high", "High heart rate"), QStringLiteral("High heart rate"));
#endif
    }

    // R14 N-10: the values in the texts as stock writes them in the language (ICU's data): number() and decimal()
    // ICU's NumberFormatter with 0-2 fraction digits (the Fitbit app's uhz.a), integer() a Java %d, clock() the best
    // "hm" / "Hm" pattern (aibv.x()); the expected texts are ICU 77's (the image's)
    void numbersInTheLanguage_data()
    {
        QTest::addColumn<QString>("locale");
        QTest::addColumn<QStringList>("expected"); // number(10000), number(1000), integer(1200), decimal(1.5), decimal(1.058), decimal(1234.5), decimal(2)
        QTest::newRow("en_GB") << "en_GB" << QStringList{"10,000", "1,000", "1200", "1.5", "1.06", "1,234.5", "2"};
        QTest::newRow("de_DE") << "de_DE" << QStringList{"10.000", "1.000", "1200", "1,5", "1,06", "1.234,5", "2"};
        QTest::newRow("fr_FR") << "fr_FR"
                               << QStringList{QStringLiteral("10 000"), QStringLiteral("1 000"), "1200", "1,5",
                                              "1,06", QStringLiteral("1 234,5"), "2"};
        QTest::newRow("es_ES") << "es_ES" << QStringList{"10.000", "1000", "1200", "1,5", "1,06", "1234,5", "2"};
        QTest::newRow("ar_EG") << "ar_EG"
                               << QStringList{QStringLiteral("١٠٬٠٠٠"),
                                              QStringLiteral("١٬٠٠٠"),
                                              QStringLiteral("١٢٠٠"),
                                              QStringLiteral("١٫٥"), QStringLiteral("١٫٠٦"),
                                              QStringLiteral("١٬٢٣٤٫٥"),
                                              QStringLiteral("٢")};
        QTest::newRow("mr_IN") << "mr_IN"
                               << QStringList{QStringLiteral("१०,०००"),
                                              QStringLiteral("१,०००"),
                                              QStringLiteral("१२००"),
                                              QStringLiteral("१.५"), QStringLiteral("१.०६"),
                                              QStringLiteral("१,२३४.५"), QStringLiteral("२")};
        // the C locale (no LANG): en_US's
        QTest::newRow("C") << "C" << QStringList{"10,000", "1,000", "1200", "1.5", "1.06", "1,234.5", "2"};
    }

    void numbersInTheLanguage()
    {
        QFETCH(QString, locale);
        QFETCH(QStringList, expected);
        const QLocale before;
        QLocale::setDefault(QLocale(locale));
        const QStringList got{HealthText::number(10000), HealthText::number(1000), HealthText::integer(1200),
                              HealthText::decimal(1.5), HealthText::decimal(1.058), HealthText::decimal(1234.5),
                              HealthText::decimal(2.0)};
        QLocale::setDefault(before);
        QCOMPARE(got, expected);
    }

    void timesInTheLanguage_data()
    {
        QTest::addColumn<QString>("locale");
        QTest::addColumn<bool>("twelve");
        QTest::addColumn<QString>("afternoon"); // 14:05
        QTest::addColumn<QString>("morning");   // 09:05
        QTest::newRow("en_US 12") << "en_US" << true << QStringLiteral("2:05 PM") << QStringLiteral("9:05 AM");
        QTest::newRow("en_GB 12") << "en_GB" << true << QStringLiteral("2:05 pm") << QStringLiteral("9:05 am");
        QTest::newRow("en_GB 24") << "en_GB" << false << "14:05" << "09:05";
        QTest::newRow("en_CA 12") << "en_CA" << true << QStringLiteral("2:05 p.m.") << QStringLiteral("9:05 a.m.");
        QTest::newRow("de_DE 24") << "de_DE" << false << "14:05" << "09:05";
        QTest::newRow("de_DE 12") << "de_DE" << true << QStringLiteral("2:05 PM") << QStringLiteral("9:05 AM");
        QTest::newRow("es_ES 24") << "es_ES" << false << "14:05" << "9:05";
        QTest::newRow("fi_FI 24") << "fi_FI" << false << "14.05" << "9.05";
        QTest::newRow("hu_HU 12") << "hu_HU" << true << QStringLiteral("du. 2:05") << QStringLiteral("de. 9:05");
        QTest::newRow("ja_JP 12") << "ja_JP" << true << QStringLiteral("午後2:05") << QStringLiteral("午前9:05");
        QTest::newRow("ko_KR 12") << "ko_KR" << true << QStringLiteral("오후 2:05") << QStringLiteral("오전 9:05");
        QTest::newRow("zh_TW 12") << "zh_TW" << true << QStringLiteral("下午2:05") << QStringLiteral("上午9:05");
        QTest::newRow("ar_EG 24") << "ar_EG" << false << QStringLiteral("١٤:٠٥")
                                  << QStringLiteral("٠٩:٠٥");
        QTest::newRow("C 12") << "C" << true << QStringLiteral("2:05 PM") << QStringLiteral("9:05 AM");
    }

    void timesInTheLanguage()
    {
        QFETCH(QString, locale);
        QFETCH(bool, twelve);
        QFETCH(QString, afternoon);
        QFETCH(QString, morning);
        const QLocale before;
        QLocale::setDefault(QLocale(locale));
        const QString a = HealthText::clock(QTime(14, 5), twelve);
        const QString m = HealthText::clock(QTime(9, 5), twelve);
        QLocale::setDefault(before);
        QCOMPARE(a, afternoon);
        QCOMPARE(m, morning);
    }

    // R22-C (p-l10n WO-10): without ICU data clock() writes the time by Qt's CLDR data of the language, its order,
    // day period words and digits, no longer the C locale's English ("2:05 PM" in every language)
    void timesWithoutIcuInTheLanguage_data()
    {
        QTest::addColumn<QString>("locale");
        QTest::addColumn<bool>("twelve");
        QTest::addColumn<QString>("afternoon"); // 14:05
        QTest::addColumn<QString>("morning");   // 09:05
        QTest::newRow("ko_KR 12") << "ko_KR" << true << QStringLiteral("오후 2:05") << QStringLiteral("오전 9:05");
        QTest::newRow("de_DE 24") << "de_DE" << false << "14:05" << "09:05";
        QTest::newRow("de_DE 12") << "de_DE" << true << "2:05 PM" << "9:05 AM";
        QTest::newRow("en_US 12") << "en_US" << true << "2:05 PM" << "9:05 AM";
        QTest::newRow("en_US 24") << "en_US" << false << "14:05" << "09:05";
        QTest::newRow("ar_EG 24") << "ar_EG" << false << QStringLiteral("١٤:٠٥") << QStringLiteral("٠٩:٠٥");
        QTest::newRow("C 12") << "C" << true << "2:05 PM" << "9:05 AM";
    }

    void timesWithoutIcuInTheLanguage()
    {
        QFETCH(QString, locale);
        QFETCH(bool, twelve);
        QFETCH(QString, afternoon);
        QFETCH(QString, morning);
        const QLocale before;
        QLocale::setDefault(QLocale(locale));
        // Qt writes some spaces as U+202F or U+00A0 (CLDR): compared as plain spaces
        auto plain = [](QString s) { return s.replace(QChar(0x202f), QLatin1Char(' ')).replace(QChar(0xa0), QLatin1Char(' ')); };
        const QString a = plain(HealthText::clockWithoutIcu(QTime(14, 5), twelve));
        const QString m = plain(HealthText::clockWithoutIcu(QTime(9, 5), twelve));
        QLocale::setDefault(before);
        QCOMPARE(a, afternoon);
        QCOMPARE(m, morning);
    }

    // the count of a plural text in the language's digits (stock's %d), the translated text and the English
    void countsInTheLanguage()
    {
        const QLocale before;
        QLocale::setDefault(QLocale(QStringLiteral("ar_EG")));
        QCOMPARE(textN("id-tst-none-n", 150, "%n step left", "%n steps left"),
                 QStringLiteral("١٥٠ steps left"));
#ifdef TST_I18N_DIR
        HealthLanguage language(QStringLiteral("sensorlogd"), QStringLiteral(TST_I18N_DIR));
        say(language, "ar_EG.utf8");
        const QString t = textN("id-health-steps-left", 150, "%n step left\nthis hour", "%n steps left\nthis hour");
        QVERIFY2(t.contains(QStringLiteral("١٥٠")) && !t.contains(QLatin1String("150")), qPrintable(t));
        QVERIFY(t.contains(QString::fromUtf8("الساعة"))); // stock's Arabic text
        say(language, "de_DE.utf8");
        QCOMPARE(textN("id-health-steps-left", 150, "%n step left\nthis hour", "%n steps left\nthis hour"),
                 QStringLiteral("Noch 150 Schritte\nin dieser Stunde"));
        say(language, "en_GB.utf8");
#endif
        QLocale::setDefault(before);
    }
};

QTEST_GUILESS_MAIN(TstLanguage)
#include "tst_language.moc"
