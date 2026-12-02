// Copyright (C) 2026 eos-mainline contributors
// This file is part of sensorlogd's tests (GPL-3.0-or-later, as sensorlogd).
//
// The day files of the batched step counter (daemon/sensorPlugins/stepCounter.*, R16 c-health): what the Health app,
// the goals and the day totals read. tst_monitor checks only the plugin's stepsTaken signal, and tst_stepcounter
// (the timer-driven plugin from before the hub's batches) is not built, so these check the written counts: a hub
// batch over midnight, a batch from before midnight that comes after the display changed the day, a counter that
// starts again with the count pending at a stop and a daemon restart after it, a restart in the same boot over
// midnight, a new boot that goes on from today's file, and the Health app's live count of today
// (StepsDataLoader::todayTotal) after midnight before the daemon has started the new day. The readings are synthetic; their time stamps are
// CLOCK_BOOTTIME microseconds, as the hub's are. The plugin's state is set through peek.h where a test needs a
// plugin that has run since yesterday.
// R22-C (c-health R4-6): days without a reading, the wall clock set back, a move west over midnight; and the cases of
// tst_stepcounter (retired with this) that had no copy here: nothing before the first reading, a fresh boot's count,
// a zero reading, the start's retry with its backoff.
#include <stdlib.h>
#include <time.h>

#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>

#include "peek.h"
#include "../common.h"
#include "../daemon/sensorPlugins/sampleTime.h"
#include "../qmlplugin/stepsDataLoader.h"
#include "testenv.h"

namespace {

const QString prefix = QStringLiteral("stepCounter");

// the CLOCK_BOOTTIME time stamp of a wall clock time, with the offset readingWallMs() keeps (sampleTime.h), so
// that the plugin reads back exactly that wall clock time (as tst_barometer)
qint64 bootUsAt(qint64 wallMs)
{
    static const qint64 off = [] {
        struct timespec ts;
        clock_gettime(CLOCK_BOOTTIME, &ts);
        const qint64 b = (qint64)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
        return readingWallMs((quint64)b) * 1000 - b;
    }();
    return wallMs * 1000 - off;
}

qint64 at(const QDate &d, int h, int m) { return QDateTime(d, QTime(h, m)).toMSecsSinceEpoch(); }

qint64 minutesAgo(int minutes) { return QDateTime::currentMSecsSinceEpoch() - minutes * 60000LL; }

QByteArray record(qint64 wallMs, int value)
{
    return QByteArray::number(wallMs / 1000) + ':' + QByteArray::number(value) + '\n';
}

FakeSensorBackend *backend()
{
    FakeSensorBackend *b = FakeSensorBackend::last(QStepCounterSensor::sensorType);
    if (!b)
        qFatal("no step counter backend");
    return b;
}

int lastValue(const QDate &day)
{
    const QStringList values = testenv::dayValues(prefix, day);
    return values.isEmpty() ? -1 : values.last().toInt();
}

bool nonDecreasing(const QStringList &values)
{
    for (int i = 1; i < values.size(); i++)
        if (values[i].toInt() < values[i - 1].toInt())
            return false;
    return true;
}

}

class TestStepDays : public QObject
{
    Q_OBJECT

    QDate today, yday;

    // a plugin that has counted since yesterday: yesterday's count starts at counter value 1000 and its last
    // record is 2000 steps at 21:00 (counter 3000)
    StepCounterPlugin *runningSinceYesterday()
    {
        testenv::writeDay(prefix, yday, record(at(yday, 21, 0), 2000));
        StepCounterPlugin *p = new StepCounterPlugin(nullptr, 600000, true);
        p->m_offsetReady = true;
        p->m_storedOffset = false;
        p->m_day = yday;
        p->m_stepsOffset = 1000;
        p->m_lastRawSteps = 3000;
        p->m_writtenSteps = 2000;
        p->m_lastReadingMs = at(yday, 21, 0);
        p->saveOffset();
        return p;
    }

    // the time stamps of a test must be in the past and within CLOCK_BOOTTIME
    bool usable(qint64 earliestWallMs, const QTime &notBefore)
    {
        return QTime::currentTime() >= notBefore && bootUsAt(earliestWallMs) > 0;
    }

private slots:
    void init()
    {
        testenv::clean();
        today = QDate::currentDate();
        yday = today.addDays(-1);
    }

    // one hub batch with yesterday evening's last steps and today's first: yesterday ends at its last count,
    // today starts from that counter value, nothing is counted twice or lost
    void aBatchOverMidnightEndsYesterdayAndStartsToday()
    {
        if (!usable(at(yday, 21, 0), QTime(0, 30)))
            QSKIP("needs a local time after 00:30 and CLOCK_BOOTTIME back to yesterday 21:00");
        QScopedPointer<StepCounterPlugin> p(runningSinceYesterday());
        FakeSensorBackend *b = backend();
        b->pushSteps(3300, bootUsAt(at(yday, 23, 45)));
        b->pushSteps(3400, bootUsAt(at(today, 0, 5)));
        p->batchIdle();
        QCOMPARE(lastValue(yday), 2300);
        QCOMPARE(testenv::dayTimes(prefix, yday).last(), at(yday, 23, 45) / 1000);
        QCOMPARE(testenv::dayValues(prefix, today), QStringList{"100"});
        QCOMPARE(lastValue(yday) + lastValue(today), 3400 - 1000);
        QCOMPARE(testenv::setting("StepCounterPrivate/stepsOffset").toInt(), 3300);
        QCOMPARE(testenv::setting("StepCounterPrivate/offsetDay").toString(), today.toString(Qt::ISODate));
    }

    // the display comes on after midnight: the day changes only once the hub's batch is over; a batch from
    // before midnight that comes after that is still yesterday's, and today counts from after it
    void aBatchDeliveredAfterTheDayChangedCountsToYesterday()
    {
        if (!usable(at(yday, 21, 0), QTime(0, 30)))
            QSKIP("needs a local time after 00:30 and CLOCK_BOOTTIME back to yesterday 21:00");
        QScopedPointer<StepCounterPlugin> p(runningSinceYesterday());
        QSignalSpy settled(p.data(), &StepCounterPlugin::batchSettled);
        p->timeUpdate();
        QCOMPARE(p->m_day, yday); // not before the batch is in
        QVERIFY(settled.wait(6000)); // nothing came: the day changes at the last count
        QCOMPARE(p->m_day, today);
        QCOMPARE(testenv::dayValues(prefix, today), QStringList{});
        FakeSensorBackend *b = backend();
        b->pushSteps(3200, bootUsAt(at(yday, 23, 30)));
        b->pushSteps(3260, bootUsAt(at(today, 0, 15)));
        p->batchIdle();
        QCOMPARE(lastValue(yday), 2200);
        QCOMPARE(testenv::dayTimes(prefix, yday).last(), at(yday, 23, 30) / 1000);
        QCOMPARE(testenv::dayValues(prefix, today), QStringList{"60"});
        QCOMPARE(lastValue(yday) + lastValue(today), 3260 - 1000);
    }

    // the hub's counter starts again from zero (hub reset, firmware reload) during the day: the day's count goes
    // on and never goes down; the count pending at a stop is written, and the daemon restarted in the same boot
    // keeps going from there
    void aCounterThatStartsAgainKeepsTheDaysCountAndARestartToo()
    {
        if (!usable(minutesAgo(70), QTime(1, 20)))
            QSKIP("needs a local time after 01:20 and 70 minutes of CLOCK_BOOTTIME");
        testenv::writeDay(prefix, today, record(minutesAgo(60), 2000));
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, true));
        p->m_offsetReady = true;
        p->m_day = today;
        p->m_stepsOffset = 1000;
        p->m_lastRawSteps = 3000;
        p->m_writtenSteps = 2000;
        p->m_lastReadingMs = minutesAgo(60);
        p->saveOffset();
        backend()->pushSteps(40, bootUsAt(minutesAgo(30)));
        backend()->pushSteps(100, bootUsAt(minutesAgo(20)));
        p->batchIdle();
        QCOMPARE(lastValue(today), 2100);
        QVERIFY2(nonDecreasing(testenv::dayValues(prefix, today)),
                 qPrintable(testenv::dayValues(prefix, today).join(' ')));
        QCOMPARE(testenv::setting("StepCounterPrivate/stepsOffset").toInt(), -2000);
        // a count not written yet (no batch end) is written when the daemon stops
        backend()->pushSteps(120, bootUsAt(minutesAgo(15)));
        QCOMPARE(lastValue(today), 2100);
        p.reset();
        QCOMPARE(lastValue(today), 2120);
        // the daemon restarts in the same boot (not fresh): the stored offset holds
        p.reset(new StepCounterPlugin(nullptr, 600000, false));
        backend()->pushSteps(150, bootUsAt(minutesAgo(5)));
        p->batchIdle();
        QCOMPARE(lastValue(today), 2150);
        QVERIFY(nonDecreasing(testenv::dayValues(prefix, today)));
    }

    // a restart in the same boot after midnight with yesterday's offset stored: yesterday's file stays as it was
    // and today starts at the counter value of yesterday's last count
    void aRestartInTheSameBootOverMidnightStartsTheDayAtYesterdaysEnd()
    {
        if (!usable(minutesAgo(10), QTime(0, 20)))
            QSKIP("needs a local time after 00:20");
        testenv::writeDay(prefix, yday, record(at(yday, 21, 0), 2000));
        testenv::setSetting("StepCounterPrivate/stepsOffset", 1000);
        testenv::setSetting("StepCounterPrivate/offsetDay", yday.toString(Qt::ISODate));
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, false));
        backend()->pushSteps(3500, bootUsAt(minutesAgo(5)));
        p->batchIdle();
        QCOMPARE(testenv::dayValues(prefix, yday), QStringList{"2000"});
        QCOMPARE(testenv::dayValues(prefix, today), QStringList{"500"});
        QCOMPARE(testenv::setting("StepCounterPrivate/stepsOffset").toInt(), 3000);
        QCOMPARE(testenv::setting("StepCounterPrivate/offsetDay").toString(), today.toString(Qt::ISODate));
    }

    // a new boot (the hub's counter starts from zero at every boot) with today's file there: today goes on from
    // its last count, also when the boot is not seen as new (boot id unreadable) and the old offset is stored
    void aNewBootGoesOnFromTodaysFile_data()
    {
        QTest::addColumn<bool>("fresh");
        QTest::newRow("fresh daemon") << true;
        QTest::newRow("stale offset of the last boot") << false;
    }

    void aNewBootGoesOnFromTodaysFile()
    {
        QFETCH(bool, fresh);
        if (!usable(minutesAgo(70), QTime(1, 20)))
            QSKIP("needs a local time after 01:20 and 70 minutes of CLOCK_BOOTTIME");
        testenv::writeDay(prefix, today, record(minutesAgo(60), 2000));
        testenv::setSetting("StepCounterPrivate/stepsOffset", 5000);
        testenv::setSetting("StepCounterPrivate/offsetDay", today.toString(Qt::ISODate));
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, fresh));
        backend()->pushSteps(30, bootUsAt(minutesAgo(15)));
        backend()->pushSteps(90, bootUsAt(minutesAgo(5)));
        p->batchIdle();
        const QStringList values = testenv::dayValues(prefix, today);
        QCOMPARE(values.first(), QString("2000"));
        QCOMPARE(values.last(), QString("2060"));
        QVERIFY2(nonDecreasing(values), qPrintable(values.join(' ')));
    }

    // the Health app's live count of today (StepsDataLoader::todayTotal: the counter's reading minus the stored
    // offset) after midnight, before the daemon has started the new day (it does so at the first reading taken
    // after midnight, or once the hub's batch is in after the display came on): today has no steps yet, so its
    // count is 0, not yesterday's total. R16 c-health found this failing on image 89 (it returned yesterday's
    // 2000); R17 health: StepsDataLoader takes StepCounterPrivate/offsetDay into account.
    void theAppsTodayCountAfterMidnightIsNotYesterdays()
    {
        testenv::writeDay(prefix, yday, record(at(yday, 21, 0), 2000));
        testenv::setSetting("StepCounterPrivate/stepsOffset", 1000); // yesterday's count started at counter 1000
        testenv::setSetting("StepCounterPrivate/offsetDay", yday.toString(Qt::ISODate));
        StepsDataLoader loader;
        FakeSensorBackend *counter = FakeSensorBackend::last(QStepCounterSensor::sensorType);
        QVERIFY(counter && counter->running());
        QCOMPARE(loader.getTotalForDate(yday), 2000);
        counter->pushSteps(3000); // no step since yesterday's last count
        const int none = loader.getTodayTotal();
        qInfo("todayTotal with no step since midnight: %d (expected 0)", none);
        QCOMPARE(none, 0);
        counter->pushSteps(3040); // 40 steps after midnight
        const int forty = loader.getTodayTotal();
        qInfo("todayTotal after 40 steps since midnight: %d (expected 40)", forty);
        QCOMPARE(forty, 40);
        // once the daemon has started the day (offset at yesterday's last counter value) it is right
        testenv::setSetting("StepCounterPrivate/stepsOffset", 3000);
        testenv::setSetting("StepCounterPrivate/offsetDay", today.toString(Qt::ISODate));
        QCOMPARE(loader.getTodayTotal(), 40);
    }

    // R17 health: no step at all yesterday (the counter is on-change: no reading, the daemon did not start that
    // day), so the offset is from the day before: today's count starts at that day's last count too
    void theAppsTodayCountAfterADayWithoutStepsIsToday()
    {
        const QDate before = yday.addDays(-1);
        testenv::writeDay(prefix, before, record(at(before, 21, 0), 1500));
        testenv::setSetting("StepCounterPrivate/stepsOffset", 500); // that day's count started at counter 500
        testenv::setSetting("StepCounterPrivate/offsetDay", before.toString(Qt::ISODate));
        StepsDataLoader loader;
        FakeSensorBackend *counter = FakeSensorBackend::last(QStepCounterSensor::sensorType);
        QVERIFY(counter && counter->running());
        counter->pushSteps(2030); // 30 steps today
        QCOMPARE(loader.getTodayTotal(), 30);
        QCOMPARE(loader.getTotalForDate(yday), 0);
        // a counter that started again since (below that day's end): what today's file has, here nothing
        counter->pushSteps(12);
        QCOMPARE(loader.getTodayTotal(), 0);
    }

    // ---- R22-C (c-health R4-6): the clock and the calendar moving under the plugin ----

    // R6 (tst_stepcounter's dateJumpOfSeveralDaysWritesNothing on the batched plugin): no step reading for days (the
    // watch in a drawer, the counter on-change): the first reading after them starts today at the last count before
    // them, so the steps it adds count to today; nothing is written for the days between or into the last day's file
    void severalDaysWithoutAReadingStartTodayAtTheLastCount()
    {
        if (!usable(minutesAgo(10), QTime(0, 20)))
            QSKIP("needs a local time after 00:20 and 10 minutes of CLOCK_BOOTTIME");
        const QDate d3 = today.addDays(-3);
        testenv::writeDay(prefix, d3, record(at(d3, 21, 0), 2000));
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, true));
        p->m_offsetReady = true;
        p->m_storedOffset = false;
        p->m_day = d3;
        p->m_stepsOffset = 1000;
        p->m_lastRawSteps = 3000;
        p->m_writtenSteps = 2000;
        p->m_lastReadingMs = at(d3, 21, 0);
        p->saveOffset();
        QSignalSpy taken(p.data(), &StepCounterPlugin::stepsTaken);
        backend()->pushSteps(3050, bootUsAt(minutesAgo(5)));
        p->batchIdle();
        QCOMPARE(testenv::dayValues(prefix, today), QStringList{"50"});
        QCOMPARE(testenv::dayValues(prefix, d3), QStringList{"2000"});
        QVERIFY(!QFile::exists(testenv::dayFile(prefix, today.addDays(-1))));
        QVERIFY(!QFile::exists(testenv::dayFile(prefix, today.addDays(-2))));
        QCOMPARE(testenv::setting("StepCounterPrivate/stepsOffset").toInt(), 3000);
        QCOMPARE(testenv::setting("StepCounterPrivate/offsetDay").toString(), today.toString(Qt::ISODate));
        // the 50 steps reach the Health monitor once, at the reading's time
        QCOMPARE(taken.size(), 1);
        QCOMPARE(taken.first().at(1).toInt(), 50);
    }

    // R4: the wall clock set back while the daemon runs (a time sync): readings now dated before the newest one
    // counted are taken as replays and change nothing until the clock passes that time again; the counter is
    // cumulative, so the day's total is right then and the file never goes down (the Health monitor gets the steps
    // in between as one lump at that time)
    void aClockSetBackDropsReadingsUntilItPassesTheLastOne()
    {
        if (!usable(minutesAgo(45), QTime(0, 50)))
            QSKIP("needs a local time after 00:50 and 45 minutes of CLOCK_BOOTTIME");
        const qint64 last = minutesAgo(10);
        testenv::writeDay(prefix, today, record(last, 2000));
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, true));
        p->m_offsetReady = true;
        p->m_day = today;
        p->m_stepsOffset = 1000;
        p->m_lastRawSteps = 3000;
        p->m_writtenSteps = 2000;
        p->m_lastReadingMs = last;
        p->saveOffset();
        QSignalSpy taken(p.data(), &StepCounterPlugin::stepsTaken);
        // the clock went back by half an hour: the next readings are dated 40 and 35 minutes ago
        backend()->pushSteps(3100, bootUsAt(minutesAgo(40)));
        backend()->pushSteps(3200, bootUsAt(minutesAgo(35)));
        p->batchIdle();
        QCOMPARE(testenv::dayValues(prefix, today), QStringList{"2000"});
        QCOMPARE(taken.size(), 0);
        QCOMPARE(p->m_lastReadingMs, last);
        // past the last one counted: the day's whole count, the steps since as one lump
        backend()->pushSteps(3300, bootUsAt(minutesAgo(5)));
        p->batchIdle();
        QCOMPARE(testenv::dayValues(prefix, today), (QStringList{"2000", "2300"}));
        QCOMPARE(taken.size(), 1);
        QCOMPARE(taken.first().at(1).toInt(), 300);
    }

    // R5: travel west over midnight: just after midnight the time zone moves two hours west, so the readings that
    // follow are dated the evening before. They take the late-batch path: counted to that evening's day (the day's
    // file goes on from its total), today keeps what it had, nothing is lost or counted twice
    void travellingWestOverMidnightCountsTheEveningToItsDay()
    {
        if (!usable(minutesAgo(25), QTime(0, 0)))
            QSKIP("needs 25 minutes of CLOCK_BOOTTIME");
        const QByteArray tzBefore = qgetenv("TZ");
        // zone A: its local time is 00:30 now; zone B: two hours west of it (22:30 the evening before)
        const QDateTime utc = QDateTime::currentDateTimeUtc();
        int offsetMin = (30 - (utc.time().hour() * 60 + utc.time().minute()) + 24 * 60) % (24 * 60);
        if (offsetMin > 14 * 60)
            offsetMin -= 24 * 60;
        auto posix = [](const char *name, int east) {
            const int a = qAbs(east);
            return QByteArray(name) + (east >= 0 ? "-" : "+") + QByteArray::number(a / 60) + ":"
                   + QByteArray::number(a % 60).rightJustified(2, '0');
        };
        qputenv("TZ", posix("AAA", offsetMin));
        tzset();
        const QDate dayA = QDate::currentDate();
        const QTime nowA = QTime::currentTime();
        const bool zoneOk = nowA >= QTime(0, 25) && nowA <= QTime(0, 35);
        const QDate before = dayA.addDays(-1);
        testenv::writeDay(prefix, before, record(QDateTime(before, QTime(21, 0)).toMSecsSinceEpoch(), 2000));
        testenv::writeDay(prefix, dayA, record(minutesAgo(20), 40));
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, true));
        p->m_offsetReady = true;
        p->m_day = dayA;
        p->m_stepsOffset = 3000;  // the day began at counter value 3000 (the evening before ended at 2000 steps)
        p->m_lastRawSteps = 3040;
        p->m_writtenSteps = 40;
        p->m_lastReadingMs = minutesAgo(20);
        p->saveOffset();
        // the zone moves two hours west
        qputenv("TZ", posix("BBB", offsetMin - 120));
        tzset();
        const bool westOk = QDate::currentDate() == before;
        backend()->pushSteps(3100, bootUsAt(minutesAgo(5)));
        p->batchIdle();
        const QStringList evening = testenv::dayValues(prefix, before);
        const QStringList day = testenv::dayValues(prefix, dayA);
        const int offsetAfter = testenv::setting("StepCounterPrivate/stepsOffset").toInt();
        if (tzBefore.isNull())
            qunsetenv("TZ");
        else
            qputenv("TZ", tzBefore);
        tzset();
        QVERIFY2(zoneOk && westOk, "the test's zones");
        // the 60 steps after the move are the evening's: its file goes on from its 2000
        QCOMPARE(evening, (QStringList{"2000", "2060"}));
        // the day keeps its 40, and its count goes on from them (counter 3100 is 40 into it)
        QCOMPARE(day, QStringList{"40"});
        QCOMPARE(offsetAfter, 3100 - 40);
        // every step once: 2000 + 60 in the evening, 40 in the day (counter 1000 .. 3100)
        QCOMPARE(evening.last().toInt() + day.last().toInt(), 3100 - 1000);
    }

    // ---- R22-C: tst_stepcounter's cases that had no copy on the batched plugin (that program is retired) ----

    // nothing is written before the first real reading; a reading without a time stamp (sensorfw's initial value)
    // is none
    void noRecordBeforeTheFirstReading()
    {
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, true));
        QVERIFY(backend()->running());
        QVERIFY(p->stepcounterSensor->isAlwaysOn());
        p->triggerRecording();
        QVERIFY(testenv::dayLines(prefix).isEmpty());
        backend()->pushSteps(1234, 0);
        QVERIFY(!p->m_offsetReady);
        p->triggerRecording();
        QVERIFY(testenv::dayLines(prefix).isEmpty());
    }

    // a fresh boot with no file today: the counter's steps so far are today's (the hub's counter starts at boot);
    // a zero reading is not a counter that started again
    void aFreshBootCountsFromZeroAndAZeroIsNotARestart()
    {
        if (!usable(minutesAgo(10), QTime(0, 15)))
            QSKIP("needs a local time after 00:15 and 10 minutes of CLOCK_BOOTTIME");
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, true));
        backend()->pushSteps(1000, bootUsAt(minutesAgo(9)));
        QVERIFY(p->m_offsetReady);
        QCOMPARE(p->m_stepsOffset, 0);
        QCOMPARE(testenv::setting("StepCounterPrivate/stepsOffset").toInt(), 0);
        p->triggerRecording();
        backend()->pushSteps(0, bootUsAt(minutesAgo(8)));
        QCOMPARE(p->m_stepsOffset, 0);
        QCOMPARE(p->m_lastRawSteps, 1000);
        p->triggerRecording();
        backend()->pushSteps(1100, bootUsAt(minutesAgo(7)));
        p->triggerRecording();
        QCOMPARE(testenv::dayValues(prefix, today), (QStringList{"1000", "1100"}));
    }

    // the start's retry with its backoff (sensorfwd not up yet; this used to spin a core), a new sensor each time
    void startFailureRetriesWithBackoff()
    {
        const QByteArray type = QStepCounterSensor::sensorType;
        FakeSensorBackend::failStarts(type, 1000);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("^step counter did not start, retrying in 30 s"));
        QScopedPointer<StepCounterPlugin> p(new StepCounterPlugin(nullptr, 600000, true));
        QVERIFY(!p->stepcounterSensor->isActive());
        QVERIFY(p->m_retryTimer->isActive());
        QVERIFY(p->m_retryTimer->isSingleShot());
        QCOMPARE(p->m_retryTimer->interval(), 30000);
        const QList<int> expected = {60000, 120000, 240000, 480000, 960000, 1800000, 1800000};
        for (int delay : expected) {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("^step counter did not start"));
            QVERIFY(QMetaObject::invokeMethod(p.data(), "retryStart"));
            QCOMPARE(p->m_retryTimer->interval(), delay);
        }
        QCOMPARE(FakeSensorBackend::created(type), 1 + expected.size());
        FakeSensorBackend::failStarts(type, 0);
        QVERIFY(QMetaObject::invokeMethod(p.data(), "retryStart"));
        QVERIFY(p->stepcounterSensor->isActive());
        QCOMPARE(p->m_retryDelay, 30000);
        // a backend that could not be made at all is retried the same way
        FakeSensorBackend::failCreates(type, 1);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("^step counter did not start"));
        QVERIFY(QMetaObject::invokeMethod(p.data(), "retryStart"));
        QVERIFY(p->m_retryTimer->isActive());
        p->m_retryTimer->start(10);
        QTRY_VERIFY(p->stepcounterSensor->isActive());
    }
};

SENSORLOGD_TEST_MAIN(TestStepDays)
#include "tst_stepdays.moc"
