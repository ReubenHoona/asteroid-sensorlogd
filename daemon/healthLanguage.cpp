/*
 * Copyright (C) 2026 eos
 * This file is part of sensorlogd, a sensor logger for the AsteroidOS smartwatch OS.
 *
 * sensorlogd is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.
 * sensorlogd is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "healthLanguage.h"
#include "eoscatalogues.h"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QFileInfo>
#include <QTime>
#include <QTranslator>

#include <cmath>

#include <unicode/udat.h>
#include <unicode/udatpg.h>

static const char LOCALE1_PATH[] = "/org/freedesktop/locale1";
static const char LOCALE1_SERVICE[] = "org.freedesktop.locale1";
static const char LOCALE1_INTERFACE[] = "org.freedesktop.locale1";
static const char PROPERTIES_INTERFACE[] = "org.freedesktop.DBus.Properties";

QString HealthText::text(const char *id, const char *english)
{
    const QString t = qtTrId(id);
    return t == QLatin1String(id) ? QString::fromUtf8(english) : t;
}

// the count Qt wrote for %n (ASCII digits) in the language's digits; a number of other digits stays
static QString countInLanguage(const QString &text, int n)
{
    const QString ascii = QString::number(n);
    const QString local = HealthText::integer(n);
    if (local == ascii)
        return text;
    auto digit = [&text](qsizetype i) {
        return i >= 0 && i < text.size() && text.at(i) >= QLatin1Char('0') && text.at(i) <= QLatin1Char('9');
    };
    QString out;
    qsizetype from = 0;
    for (qsizetype at = text.indexOf(ascii); at >= 0; at = text.indexOf(ascii, at + ascii.size())) {
        if (digit(at - 1) || digit(at + ascii.size()))
            continue;
        out += QStringView(text).mid(from, at - from);
        out += local;
        from = at + ascii.size();
    }
    out += QStringView(text).mid(from);
    return out;
}

QString HealthText::textN(const char *id, int n, const char *englishOne, const char *englishOther)
{
    const QString t = qtTrId(id, n);
    if (t != QLatin1String(id))
        return countInLanguage(t, n);
    return QString::fromUtf8(n == 1 ? englishOne : englishOther).replace(QLatin1String("%n"), integer(n));
}

// the locale the values are written in: the default one (the daemon's language); C as en_US
static QLocale valueLocale()
{
    const QLocale locale;
    return locale.language() == QLocale::C ? QLocale(QLocale::English, QLocale::UnitedStates) : locale;
}

QString HealthText::number(qint64 n)
{
    return valueLocale().toString(n);
}

QString HealthText::decimal(double v)
{
    // rounded to two places, its shortest form has at most two
    return valueLocale().toString(std::round(v * 100.0) / 100.0, 'f', QLocale::FloatingPointShortest);
}

QString HealthText::integer(qint64 n)
{
    QLocale locale = valueLocale();
    locale.setNumberOptions(locale.numberOptions() | QLocale::OmitGroupSeparator);
    return locale.toString(n);
}

QString HealthText::clock(const QTime &time, bool twelveHour)
{
    const QByteArray locale = valueLocale().name().toLatin1();
    const char16_t skeleton[] = { twelveHour ? u'h' : u'H', u'm', 0 };
    UErrorCode status = U_ZERO_ERROR;
    QString text;
    UChar pattern[64];
    int32_t length = 0;
    if (UDateTimePatternGenerator *generator = udatpg_open(locale.constData(), &status)) {
        length = udatpg_getBestPattern(generator, skeleton, 2, pattern, 64, &status);
        udatpg_close(generator);
    }
    // the wall time as the daemon has it (Qt's local time), on a UTC calendar: ICU's own zone would need the TZ
    // name ICU knows, and the hours are all that is written
    UDateFormat *format = nullptr;
    if (U_SUCCESS(status) && length > 0)
        format = udat_open(UDAT_PATTERN, UDAT_PATTERN, locale.constData(), u"UTC", -1, pattern, length, &status);
    if (format) {
        UChar out[64];
        const int32_t n = udat_format(format, time.msecsSinceStartOfDay(), out, 64, nullptr, &status);
        if (U_SUCCESS(status))
            text = QString(reinterpret_cast<const QChar *>(out), n);
        udat_close(format);
    }
    // no ICU data: Qt's own CLDR data of the language (R22-C, p-l10n WO-10; before, the C locale's English)
    if (text.isEmpty())
        text = clockWithoutIcu(time, twelveHour);
    return text;
}

QString HealthText::clockWithoutIcu(const QTime &time, bool twelveHour)
{
    const QLocale locale = valueLocale();
    const QString shortFormat = locale.timeFormat(QLocale::ShortFormat);
    // does the locale's short time have a day period (AM/PM) outside quoted text, i.e. 12 hours?
    bool period = false;
    bool quoted = false;
    for (const QChar c : shortFormat) {
        if (c == QLatin1Char('\''))
            quoted = !quoted;
        else if (!quoted && (c == QLatin1Char('a') || c == QLatin1Char('A')))
            period = true;
    }
    // the locale's own when it has the hours asked for ("AP h:mm" in Korean, "HH:mm" in German), else the hours asked
    // for with the locale's day period words and digits
    const QString format = period == twelveHour ? shortFormat
                                                : twelveHour ? QStringLiteral("h:mm AP") : QStringLiteral("HH:mm");
    return locale.toString(time, format);
}

HealthLanguage::HealthLanguage(const QString &name, const QString &directory, QObject *parent)
    : QObject(parent), m_name(name), m_dir(directory), m_lang(qEnvironmentVariable("LANG")), m_bus(QString())
{
}

HealthLanguage::~HealthLanguage()
{
    remove();
}

void HealthLanguage::remove()
{
    if (m_translator) {
        QCoreApplication::removeTranslator(m_translator);
        delete m_translator;
        m_translator = nullptr;
    }
}

QString HealthLanguage::nearest(const QString &name, const QString &directory, const QLocale &locale)
{
    return EosCatalogues::nearest(name, directory, locale);
}

bool HealthLanguage::install()
{
    remove();
    // the locale's catalogue as every program of the image chooses it (eoscatalogues.h): an English region of
    // en_001 (en_NZ, en_AU...) reads en_GB's, a region without one its language's (de_AT: de_DE); the build's
    // English catalogue has one form for every count ("1 steps left"): the code's English is better
    QTranslator *t = new QTranslator(this);
    if (!EosCatalogues::load(t, m_name, m_dir, QLocale())
        || QFileInfo(t->filePath()).fileName() == m_name + QStringLiteral(".en.qm")) {
        delete t;
        return false;
    }
    QCoreApplication::installTranslator(t);
    m_translator = t;
    return true;
}

bool HealthLanguage::watch(const QDBusConnection &bus)
{
    if (!bus.isConnected())
        return false;
    m_bus = bus;
    // no sender in the match: only localed has this path, and a match on its bus-activated name would have QtDBus
    // follow its NameOwnerChanged every time localed starts and exits
    return m_bus.connect(QString(), QLatin1String(LOCALE1_PATH), QLatin1String(PROPERTIES_INTERFACE),
                         QStringLiteral("PropertiesChanged"), this,
                         SLOT(propertiesChanged(QString,QVariantMap,QStringList)));
}

QString HealthLanguage::langOf(const QStringList &locale)
{
    for (const QString &entry : locale) {
        if (entry.startsWith(QLatin1String("LANG=")))
            return entry.mid(5).trimmed();
    }
    return QString();
}

static QStringList stringList(const QVariant &v)
{
    if (v.canConvert<QDBusArgument>())
        return qdbus_cast<QStringList>(v.value<QDBusArgument>());
    if (v.canConvert<QDBusVariant>())
        return stringList(v.value<QDBusVariant>().variant());
    return v.toStringList();
}

void HealthLanguage::propertiesChanged(const QString &interface, const QVariantMap &changed,
                                       const QStringList &invalidated)
{
    if (interface != QLatin1String(LOCALE1_INTERFACE))
        return;
    const auto it = changed.constFind(QStringLiteral("Locale"));
    if (it != changed.constEnd()) {
        apply(langOf(stringList(it.value())));
        return;
    }
    // announced without its value: asked for once
    if (invalidated.contains(QStringLiteral("Locale")))
        fetch();
}

void HealthLanguage::fetch()
{
    if (!m_bus.isConnected())
        return;
    QDBusMessage get = QDBusMessage::createMethodCall(QLatin1String(LOCALE1_SERVICE), QLatin1String(LOCALE1_PATH),
                                                      QLatin1String(PROPERTIES_INTERFACE), QStringLiteral("Get"));
    get << QLatin1String(LOCALE1_INTERFACE) << QStringLiteral("Locale");
    QDBusPendingCallWatcher *w = new QDBusPendingCallWatcher(m_bus.asyncCall(get), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *call) {
        QDBusPendingReply<QDBusVariant> reply = *call;
        if (!reply.isError())
            apply(langOf(stringList(reply.value().variant())));
        call->deleteLater();
    });
}

bool HealthLanguage::apply(const QString &lang)
{
    if (lang.isEmpty() || lang == m_lang)
        return false;
    m_lang = lang;
    qputenv("LANG", lang.toUtf8());
    QLocale::setDefault(QLocale(lang));
    install();
    emit languageChanged(lang);
    return true;
}
