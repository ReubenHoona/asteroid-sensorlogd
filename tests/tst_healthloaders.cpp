// The QML plugin's Health classes: HealthMetricsLoader (distance, energy, floors, zones, Active Zone Minutes and
// hourly activity of a day from the step day files, the heart rate database and the barometer, with the Health
// profile; the one steps goal), SleepDataLoader (the stored night, or one estimated from the logs) and the
// LoggerSettings of the Health features (the single steps goal in dconf, reminders, alerts, auto exercise, each
// change told to the daemon over D-Bus), WorkoutLoader, the day rows of health.db, the energy formula for the
// Exercise app, and the loaders reading again when the daemon says health.db changed. The days are the day before
// today (a whole day; today is cut at now).
#include <QDBusConnection>
#include <QDBusMessage>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTest>

#include "../common.h"
#include "../metrics/healthData.h"
#include "../qmlplugin/healthMetricsLoader.h"
#include "../qmlplugin/loggerSettings.h"
#include "../qmlplugin/sleepDataLoader.h"
#include "../qmlplugin/workoutLoader.h"
#include "../store/healthDb.h"
#include "../store/healthImport.h"
#include "peek.h"
#include "testenv.h"

using namespace Health;

class FakeLogger : public QObject
{
    Q_OBJECT
public:
    int healthCalls = 0;
    QList<bool> workouts;
public slots:
    void healthSettingsChanged() { healthCalls++; }
    void setWorkoutActive(bool active) { workouts << active; }
    void resetup() {}
};

namespace {

qint64 ms(const QDate &d, int h, int m = 0, int s = 0) { return QDateTime(d, QTime(h, m, s)).toMSecsSinceEpoch(); }

QByteArray rec(qint64 timeMs, int value) { return QByteArray::number(timeMs / 1000) + ":" + QByteArray::number(value) + "\n"; }

void profileMale175()
{
    MGConfItem::setTestValue("/org/asteroidos/health/profile/gender", "male");
    MGConfItem::setTestValue("/org/asteroidos/health/profile/height-cm", 175);
    MGConfItem::setTestValue("/org/asteroidos/health/profile/weight-kg", 70);
    MGConfItem::setTestValue("/org/asteroidos/health/profile/age", 30);
    MGConfItem::setTestValue("/org/asteroidos/health/profile/resting-hr", 60);
}

}

class TestHealthLoaders : public QObject
{
    Q_OBJECT
    FakeLogger daemon;
    QDate day() const { return QDate::currentDate().addDays(-1); }

    void addHeart(const QDate &d, int h, int m, int minutes, int bpm, int accuracy = 4)
    {
        HeartrateDb db(heartrateDbPath());
        QVector<HeartrateDb::Reading> rows;
        for (int i = 0; i < minutes; i++)
            rows.append({ms(d, h, m) + (qint64)i * 60000 + 30000, bpm, accuracy});
        QVERIFY(db.add(rows));
    }

    // a day with: steps 300 by 9:09 and 600 by 9:19 (hour 9: 600), 1100 by 14:10 (hour 14: 500); heart rate 10
    // moderate minutes at 7:00 and 5 vigorous at 7:10; the barometer climbing 10 m at 9:00-9:10
    void makeDay(const QDate &d)
    {
        testenv::writeDay("stepCounter", d, rec(ms(d, 9, 9), 300) + rec(ms(d, 9, 19), 600) + rec(ms(d, 14, 10), 1100));
        addHeart(d, 7, 0, 10, 120);
        addHeart(d, 7, 10, 5, 150);
        testenv::writeDay("barometer-raw", d, rec(ms(d, 9, 0), 100000) + rec(ms(d, 9, 10), 99880));
    }

private slots:
    void initTestCase()
    {
        QVERIFY2(QDBusConnection::sessionBus().isConnected(), "run under dbus-run-session");
        QVERIFY(QDBusConnection::sessionBus().registerObject("/org/asteroid/sensorlogd/logger", &daemon,
                                                             QDBusConnection::ExportAllSlots));
        QVERIFY(QDBusConnection::sessionBus().registerService("org.asteroid.sensorlogd.logger"));
    }

    void init()
    {
        testenv::clean();
        MGConfItem::clearTestValues();
        for (const char *p : {"stepCounter", "heartrateMonitor", "barometer-raw", "sleep"})
            setupFilePath(p);
        daemon.healthCalls = 0;
        daemon.workouts.clear();
    }

    // ---- the metrics of a day ----
    void aDaysMetrics()
    {
        profileMale175();
        makeDay(day());
        HealthMetricsLoader loader;
        const QVariantMap s = loader.summary(day());
        QCOMPARE(s["steps"].toInt(), 1100);
        QVERIFY(qAbs(s["distanceM"].toDouble() - 1100 * 0.72625) < 1e-6);
        QVERIFY(qAbs(s["strideM"].toDouble() - 0.72625) < 1e-9);
        QCOMPARE(s["floors"].toInt(), 3);
        QCOMPARE(s["zoneModerate"].toInt(), 10);
        QCOMPARE(s["zoneVigorous"].toInt(), 5);
        QCOMPARE(s["zoneLight"].toInt(), 0);
        QCOMPARE(s["azm"].toInt(), 10 + 2 * 5);
        QCOMPARE(s["hoursTotal"].toInt(), 9);
        QCOMPARE(s["hoursMet"].toInt(), 2); // hour 9 (600) and hour 14 (500)
        QCOMPARE(s["hourSteps"].toList()[9].toInt(), 600);
        QCOMPARE(s["hourSteps"].toList()[14].toInt(), 500);
        QCOMPARE(s["restingHr"].toInt(), 60);
        QCOMPARE(s["maxHr"].toInt(), 190);
        // energy: the whole day at rest, plus the active minutes
        const double energy = s["energyKcal"].toDouble();
        QVERIFY(energy > 1648.75);
        QVERIFY(energy < 1648.75 + 400);
        // the convenience getters are the same numbers
        QCOMPARE(loader.floors(day()), 3);
        QCOMPARE(loader.azm(day()), 20);
        QVERIFY(qAbs(loader.distanceM(day()) - 1100 * 0.72625) < 1e-6);
        QCOMPARE(loader.energyKcal(day()), (int)qRound(energy));
        const QVariantMap h = loader.hourly(day());
        QCOMPARE(h["hoursMet"].toInt(), 2);
        QCOMPARE(h["stepsPerHour"].toInt(), 250);
    }

    void anEmptyDayIsRestingEnergyOnly()
    {
        profileMale175();
        HealthMetricsLoader loader;
        const QVariantMap s = loader.summary(day());
        QCOMPARE(s["steps"].toInt(), 0);
        QCOMPARE(s["floors"].toInt(), 0);
        QCOMPARE(s["azm"].toInt(), 0);
        QCOMPARE(s["hoursMet"].toInt(), 0);
        QVERIFY(qAbs(s["energyKcal"].toDouble() - 1648.75) < 1e-6);
    }

    void todayIsCutAtNow()
    {
        profileMale175();
        HealthMetricsLoader loader;
        const QVariantMap s = loader.summary(QDate::currentDate());
        const qint64 sinceMidnight = QDateTime::currentMSecsSinceEpoch() - QDateTime(QDate::currentDate(), QTime(0, 0)).toMSecsSinceEpoch();
        QVERIFY(qAbs(s["energyKcal"].toDouble() - 1648.75 * sinceMidnight / 86400000.0) < 2.0);
    }

    void aWeeksZoneMinutesRunFromMonday()
    {
        profileMale175();
        // the day before today and the day before that, when they are in the same week as the first
        const QDate d = day();
        makeDay(d);
        HealthMetricsLoader loader;
        QCOMPARE(loader.azm(d), 20);
        QCOMPARE(loader.azmWeek(d), 20 + (d.dayOfWeek() > 1 ? loader.azm(d.addDays(-1)) : 0));
        QCOMPARE(loader.azmWeeklyGoal(), 150);
        QCOMPARE(loader.hourlyStepGoal(), 250);
        if (d.dayOfWeek() > 1) {
            const QDate before = d.addDays(-1);
            makeDay(before);
            QCOMPARE(loader.azmWeek(d), 40);
        }
    }

    // The zone minutes of days from one read of the heart rate database (the Health app's week of Active Zone
    // Minutes) are each day's summary's, today cut at now; at most 31 days
    void theZoneMinutesOfDaysAreTheSummaries()
    {
        profileMale175();
        const QDate today = QDate::currentDate();
        makeDay(day());                             // 10 moderate and 5 vigorous minutes: 20
        addHeart(day().addDays(-1), 18, 0, 20, 175); // 20 peak minutes: 40
        addHeart(day().addDays(-5), 23, 50, 20, 150); // vigorous, across midnight into the day after
        addHeart(today, 0, 0, 3, 125);               // today (cut at now as the summary is)
        HealthMetricsLoader loader;
        const QDate from = today.addDays(-6);
        const QVariantList days = loader.zoneDays(from, today);
        QCOMPARE(days.size(), 7);
        int week = 0;
        for (int i = 0; i < 7; i++) {
            const QDate d = from.addDays(i);
            const QVariantMap z = days[i].toMap();
            const QVariantMap s = loader.summary(d);
            QCOMPARE(z["date"].toDate(), d);
            for (const char *k : {"zoneLight", "zoneModerate", "zoneVigorous", "zonePeak", "azm"})
                QCOMPARE(z[k].toInt(), s[k].toInt());
            if (d >= today.addDays(1 - today.dayOfWeek()))
                week += z["azm"].toInt();
        }
        QCOMPARE(days[5].toMap()["azm"].toInt(), 20);
        QCOMPARE(days[4].toMap()["zonePeak"].toInt(), 20);
        QCOMPARE(days[4].toMap()["azm"].toInt(), 40);
        QCOMPARE(days[0].toMap()["zoneVigorous"].toInt() + days[1].toMap()["zoneVigorous"].toInt(), 20);
        QCOMPARE(loader.azmWeek(today), week);
        QCOMPARE(loader.zoneDays(day(), day()).size(), 1);
        QVERIFY(loader.zoneDays(today, day()).isEmpty());
        QVERIFY(loader.zoneDays(QDate(), today).isEmpty());
        QCOMPARE(loader.zoneDays(today.addDays(-30), today).size(), 31);
        QVERIFY(loader.zoneDays(today.addDays(-31), today).isEmpty());
    }

    // The profile is read from dconf once and kept (a summary a day read its seven keys each time), and a change of
    // any of its keys after the first call is seen at the next one and told (profileChanged, dataChanged)
    void theProfileIsKeptAndAChangeAfterTheFirstCallIsSeen()
    {
        profileMale175();
        makeDay(day());
        HealthMetricsLoader loader;
        QSignalSpy profileSpy(&loader, &HealthMetricsLoader::profileChanged);
        QSignalSpy dataSpy(&loader, &HealthMetricsLoader::dataChanged);
        const int before = MGConfItem::testCreated();
        const QVariantMap first = loader.summary(day());
        QCOMPARE(MGConfItem::testCreated() - before, HealthProfile::keys().size());
        for (int i = 1; i < 7; i++)
            loader.summary(day().addDays(-i));
        loader.zoneDays(day().addDays(-6), day());
        loader.zones();
        loader.maxHr();
        loader.restingHr();
        QCOMPARE(MGConfItem::testCreated() - before, HealthProfile::keys().size()); // none read again
        QCOMPARE(profileSpy.count(), 0);

        const QString P = "/org/asteroidos/health/profile/";
        MGConfItem::setTestValue(P + "height-cm", 190);
        QCOMPARE(profileSpy.count(), 1);
        QCOMPARE(dataSpy.count(), 1);
        QVERIFY(qAbs(loader.summary(day())["strideM"].toDouble() - 190 * 0.415 / 100) < 1e-9);
        MGConfItem::setTestValue(P + "weight-kg", 90);
        QVERIFY(loader.summary(day())["energyKcal"].toDouble() > first["energyKcal"].toDouble() + 100);
        MGConfItem::setTestValue(P + "birth-date", QDate::currentDate().addYears(-40).toString(Qt::ISODate));
        QCOMPARE(loader.maxHr(), 180);
        QCOMPARE(loader.summary(day())["maxHr"].toInt(), 180);
        MGConfItem::setTestValue(P + "age", 50); // the birth date comes first
        QCOMPARE(loader.maxHr(), 180);
        MGConfItem::setTestValue(P + "gender", "female");
        QVERIFY(qAbs(loader.summary(day())["strideM"].toDouble() - 190 * 0.413 / 100) < 1e-9);
        MGConfItem::setTestValue(P + "resting-hr", 50);
        QCOMPARE(loader.restingHr(), 50);
        QCOMPARE(loader.zones()[0].toMap()["startBpm"].toInt(), 50);
        QCOMPARE(loader.sleepGoal(), 480);
        MGConfItem::setTestValue("/org/asteroidos/ux/sleep-goal", 420);
        QCOMPARE(loader.sleepGoal(), 420); // R5 E-22
        QCOMPARE(profileSpy.count(), 7);
        QCOMPARE(dataSpy.count(), 7);
        MGConfItem::setTestValue(P + "height-cm", 190); // the same value: no change
        QCOMPARE(profileSpy.count(), 7);
        // the numbers are those of a loader that reads the profile now
        HealthMetricsLoader fresh;
        QCOMPARE(loader.summary(day()), fresh.summary(day()));
        QCOMPARE(loader.zoneDays(day().addDays(-6), day()), fresh.zoneDays(day().addDays(-6), day()));
        QCOMPARE(MGConfItem::testCreated() - before, 2 * HealthProfile::keys().size());
    }

    // R5 E-09: the day's cardio load and its target: the closed days' loads from health.db, the day's own from its
    // minutes; the summary has it too
    void theCardioLoadAndItsTarget()
    {
        profileMale175();
        const QDate d = day();
        HealthDb store(healthDbPath());
        // no history: calibrating, 7 days to go
        addHeart(d, 7, 0, 30, 150);
        HealthMetricsLoader loader;
        QVariantMap c = loader.cardioLoad(d);
        QVERIFY(!c["hasTarget"].toBool());
        QCOMPARE(c["daysLeft"].toInt(), 7);
        QCOMPARE(c["state"].toString(), QString());
        const int load = c["load"].toInt();
        QVERIFY(load > 20);
        QCOMPARE(qRound(loader.summary(d)["cardioLoad"].toDouble()), load);
        // 7 closed days before it, 40 each: target 32-52; the day's own load decides the state
        for (int i = 1; i <= 7; i++) {
            DailyTotals t;
            t.cardioLoad = 40;
            QVERIFY(store.setDailyTotals(d.addDays(-i), t, ms(d.addDays(1 - i), 0, 30)));
        }
        // a closed day before the cardio load (none in its row) is not a day of the target
        DailyTotals old;
        QVERIFY(store.setDailyTotals(d.addDays(-8), old, ms(d.addDays(-7), 0, 30)));
        DailyRecord r;
        QVERIFY(HealthDb::readDaily(healthDbPath(), d.addDays(-8), &r));
        QCOMPARE(r.totals.cardioLoad, -1.0);
        c = loader.cardioLoad(d);
        QVERIFY(c["hasTarget"].toBool());
        QCOMPARE(c["low"].toInt(), 32);
        QCOMPARE(c["high"].toInt(), 52);
        QCOMPARE(c["state"].toString(), load < 32 ? QString("below") : load > 52 ? QString("above") : QString("in"));
        const QVariantList week = c["week"].toList();
        QCOMPARE(week.size(), 7);
        QCOMPARE(week[0].toMap()["load"].toInt(), 40);
        QCOMPARE(week[6].toMap()["load"].toInt(), load);
        QCOMPARE(week[6].toMap()["date"].toDate(), d);
    }

    // R5 E-21: the hourly page's "Most inactive today" from the day's files, the day's sleep left out
    void theHourlyActivityHasTheDaysMostInactiveSpan()
    {
        const QDate d = day();
        testenv::writeDay("stepCounter", d, rec(ms(d, 9, 0), 0) + rec(ms(d, 12, 0), 0));
        addHeart(d, 9, 0, 40, 62);  // 9:00-9:40, no steps
        addHeart(d, 10, 0, 25, 64); // 10:00-10:25
        HealthMetricsLoader loader;
        QVariantMap h = loader.hourly(d);
        QCOMPARE(h["inactiveMin"].toInt(), 40);
        QCOMPARE((qint64)h["inactiveStartMs"].toDouble(), ms(d, 9, 0));
        QCOMPARE((qint64)h["inactiveEndMs"].toDouble(), ms(d, 9, 40));
        // a nap stored for the day over 9:10-9:30: the longest is 10:00-10:25 now
        HealthDb store(healthDbPath());
        SleepNight n;
        n.wakeDate = d;
        n.valid = true;
        n.main.startMs = ms(d.addDays(-1), 23, 0);
        n.main.endMs = ms(d, 6, 30);
        n.main.asleepMin = 400;
        SleepSession nap;
        nap.startMs = ms(d, 9, 10);
        nap.endMs = ms(d, 9, 30);
        nap.asleepMin = 20;
        n.naps << nap;
        QVERIFY(store.storeNight(n, "test"));
        h = loader.hourly(d);
        QCOMPARE(h["inactiveMin"].toInt(), 25);
        QCOMPARE((qint64)h["inactiveStartMs"].toDouble(), ms(d, 10, 0));
        // a day with nothing worn: none
        QCOMPARE(loader.hourly(d.addDays(-3))["inactiveMin"].toInt(), 0);
    }

    // R5 E-18: the main goal for the Health app's ring; its keys watched
    void theMainGoalIsReadAndItsKeysWatched()
    {
        HealthMetricsLoader loader;
        QSignalSpy dataSpy(&loader, &HealthMetricsLoader::dataChanged);
        QVariantMap g = loader.mainGoal();
        QCOMPARE(g["type"].toString(), QString("steps"));
        QCOMPARE(g["target"].toDouble(), 10000.0);
        MGConfItem::setTestValue("/org/asteroidos/health/goals/main", "floors");
        QCOMPARE(dataSpy.count(), 1);
        g = loader.mainGoal();
        QCOMPARE(g["type"].toString(), QString("floors"));
        QCOMPARE(g["target"].toDouble(), 10.0);
        MGConfItem::setTestValue("/org/asteroidos/health/goals/floors", 12);
        QCOMPARE(dataSpy.count(), 2);
        QCOMPARE(loader.mainGoal()["target"].toDouble(), 12.0);
        // the steps goal is LoggerSettings' to tell: no second dataChanged from here
        MGConfItem::setTestValue("/org/asteroidos/ux/steps-goal", 9000);
        QCOMPARE(dataSpy.count(), 2);
        MGConfItem::setTestValue("/org/asteroidos/ux/steps-goal", QVariant());
        MGConfItem::setTestValue("/org/asteroidos/health/goals/main", QVariant());
        MGConfItem::setTestValue("/org/asteroidos/health/goals/floors", QVariant());
        QCOMPARE(loader.mainGoal()["type"].toString(), QString("steps"));
    }

    // R17 PH-W1: every metric's goal for the Today cards' arcs: the phone's values, the defaults where it set none
    // (or 0); a change of one of them is told as for the main goal
    void everyMetricsGoalIsReadWithTheDefaults()
    {
        HealthMetricsLoader loader;
        QSignalSpy dataSpy(&loader, &HealthMetricsLoader::dataChanged);
        QVariantMap g = loader.goals();
        QCOMPARE(g.size(), 5);
        QCOMPARE(g["steps"].toDouble(), 10000.0);
        QCOMPARE(g["calories"].toDouble(), 2000.0);
        QCOMPARE(g["distance"].toDouble(), 8047.0);
        QCOMPARE(g["floors"].toDouble(), 10.0);
        QCOMPARE(g["azm"].toDouble(), 22.0);
        MGConfItem::setTestValue("/org/asteroidos/health/goals/floors", 14);
        QCOMPARE(dataSpy.count(), 1);
        MGConfItem::setTestValue("/org/asteroidos/health/goals/distance-m", 6500);
        MGConfItem::setTestValue("/org/asteroidos/health/goals/calories", 0); // not set: the default
        MGConfItem::setTestValue("/org/asteroidos/health/goals/azm", 30);
        MGConfItem::setTestValue("/org/asteroidos/ux/steps-goal", 7500);
        g = loader.goals();
        QCOMPARE(g["floors"].toDouble(), 14.0);
        QCOMPARE(g["distance"].toDouble(), 6500.0);
        QCOMPARE(g["calories"].toDouble(), 2000.0);
        QCOMPARE(g["azm"].toDouble(), 30.0);
        QCOMPARE(g["steps"].toDouble(), 7500.0);
        // the main goal's type does not change the others
        MGConfItem::setTestValue("/org/asteroidos/health/goals/main", "azm");
        QCOMPARE(loader.goals()["floors"].toDouble(), 14.0);
        QCOMPARE(loader.mainGoal()["target"].toDouble(), 30.0);
        for (const char *key : {"/org/asteroidos/health/goals/main", "/org/asteroidos/health/goals/floors",
                                "/org/asteroidos/health/goals/distance-m", "/org/asteroidos/health/goals/calories",
                                "/org/asteroidos/health/goals/azm", "/org/asteroidos/ux/steps-goal"})
            MGConfItem::setTestValue(key, QVariant());
        QCOMPARE(loader.goals()["floors"].toDouble(), 10.0);
    }

    void readingsBelowTheAccuracyAreNotCounted()
    {
        profileMale175();
        addHeart(day(), 7, 0, 10, 150, 2); // AccuracyLow: not logged for the metrics
        HealthMetricsLoader loader;
        QCOMPARE(loader.azm(day()), 0);
    }

    void theZonesOfTheProfile()
    {
        profileMale175();
        HealthMetricsLoader loader;
        const QVariantList z = loader.zones();
        QCOMPARE(z.size(), 4);
        const QList<int> starts = {60, 112, 138, 171}, ends = {111, 137, 170, 190};
        const QStringList names = {"Light", "Moderate", "Vigorous", "Peak"};
        for (int i = 0; i < 4; i++) {
            QCOMPARE(z[i].toMap()["name"].toString(), names[i]);
            QCOMPARE(z[i].toMap()["startBpm"].toInt(), starts[i]);
            QCOMPARE(z[i].toMap()["endBpm"].toInt(), ends[i]);
        }
        QCOMPARE(loader.zoneForBpm(100), 0);
        QCOMPARE(loader.zoneForBpm(130), 1);
        QCOMPARE(loader.zoneForBpm(150), 2);
        QCOMPARE(loader.zoneForBpm(180), 3);
        QCOMPARE(loader.restingHr(), 60);
        QCOMPARE(loader.maxHr(), 190);
        QCOMPARE(loader.defaultHighBpm(), 120); // stock's, whatever the profile
        QCOMPARE(loader.defaultLowBpm(), 50);
    }

    void theRestingRateIsEstimatedWhenTheProfileHasNone()
    {
        MGConfItem::setTestValue("/org/asteroidos/health/profile/age", 40);
        HealthMetricsLoader loader;
        QCOMPARE(loader.restingHr(), 60); // no daily estimate: the default
        const QDate today = QDate::currentDate();
        addHeart(today.addDays(-1), 2, 0, 100, 52);
        QCOMPARE(loader.restingHr(), 60); // readings are not a resting rate: the daily estimate is
        {
            HealthDb db(healthDbPath());
            QVERIFY(db.setDailyRestingHr(today.addDays(-1), 52));
            QVERIFY(db.setDailyRestingHr(today.addDays(-3), 57));
            QVERIFY(db.setDailyRestingHr(today.addDays(-7), 40)); // more than a week ago
        }
        QCOMPARE(loader.restingHr(), 55); // the mean of the last 7 days', 54.5
        QCOMPARE(loader.restingHrOf(today.addDays(-1)), 52);
        QCOMPARE(loader.restingHrOf(today.addDays(-2)), -1);
        QCOMPARE(loader.maxHr(), 180);
        MGConfItem::setTestValue("/org/asteroidos/health/profile/resting-hr", 47);
        QCOMPARE(loader.restingHr(), 47);
    }

    void oneStepsGoal()
    {
        HealthMetricsLoader loader;
        QCOMPARE(loader.stepGoal(), 10000);
        MGConfItem::setTestValue("/org/asteroidos/ux/steps-goal", 7500);
        QCOMPARE(loader.stepGoal(), 7500);
    }

    // ---- sleep ----
    void theSleepLoaderEstimatesThenReadsTheStoredNight()
    {
        const QDate wake = QDate::currentDate();
        const QDate eve = wake.addDays(-1);
        addHeart(eve, 23, 0, 420, 56);
        SleepDataLoader loader;
        QVariantMap n = loader.forDate(wake);
        QVERIFY(n["valid"].toBool());
        QVERIFY(!n["stored"].toBool());
        const QVariantMap main = n["main"].toMap();
        QCOMPARE(main["startMs"].toLongLong(), ms(eve, 23, 0));
        QCOMPARE(main["asleepMin"].toInt(), 420);
        QCOMPARE(main["durationMin"].toInt(), 420);
        QCOMPARE(n["goalMin"].toInt(), 480);
        QVERIFY(!n["goalMet"].toBool());
        QVERIFY(!n["scoreLabel"].toString().isEmpty());

        // the daemon stores it in health.db: the same night, read from there
        SleepNight night = estimateNight(wake, HealthProfile(), 60);
        {
            HealthDb db(healthDbPath());
            QVERIFY(db.storeNight(night, HealthImport::SLEEP_ALGO));
            // an invalid night is not stored
            QVERIFY(!db.storeNight(SleepNight(), HealthImport::SLEEP_ALGO));
        }
        QVERIFY(!QFile::exists(sleepFilePath(wake))); // no file any more
        n = loader.forDate(wake);
        QVERIFY(n["stored"].toBool());
        QCOMPARE(n["main"].toMap()["asleepMin"].toInt(), 420);
        QCOMPARE(n["score"].toInt(), night.score);
        QVariantMap expected = night.toMap();
        expected["stored"] = true;
        expected["wakeDate"] = wake;
        QCOMPARE(n, expected);
    }

    void aNightOfTheOldFilesIsReadUntilItIsImported()
    {
        // a sensorlogd from before health.db stored the night in sleep/<date>.json
        const QDate wake = QDate::currentDate().addDays(-2);
        SleepNight old;
        old.valid = true;
        old.wakeDate = wake;
        old.main.startMs = ms(wake.addDays(-1), 23, 30);
        old.main.endMs = ms(wake, 6, 30);
        old.main.asleepMin = 400;
        old.main.awakeMin = 20;
        old.main.deepMin = 80;
        old.main.remMin = 80;
        old.main.lightMin = 240;
        old.main.avgHr = 54.5;
        old.score = 82;
        old.scoreLabel = sleepScoreLabel(82);
        QFile f(sleepFilePath(wake));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(old.toJson()).toJson(QJsonDocument::Compact));
        f.close();
        SleepDataLoader loader;
        const QVariantMap fromFile = loader.forDate(wake);
        QVERIFY(fromFile["stored"].toBool());
        QCOMPARE(fromFile["main"].toMap()["asleepMin"].toInt(), 400);
        // imported: the same answer, from health.db
        HealthDb db(healthDbPath());
        QCOMPARE(HealthImport::importSleepFile(&db, loggerRootPath(), wake.toString("yyyy-MM-dd") + ".json"), 1);
        QVERIFY(QFile::remove(sleepFilePath(wake))); // (only to see where it is read from)
        QCOMPARE(loader.forDate(wake), fromFile);
        // once the import is through, the files are not read: health.db alone says what is stored
        const QDate other = wake.addDays(-1);
        old.wakeDate = other;
        QFile g(sleepFilePath(other));
        QVERIFY(g.open(QIODevice::WriteOnly));
        g.write(QJsonDocument(old.toJson()).toJson(QJsonDocument::Compact));
        g.close();
        QVERIFY(loader.forDate(other)["stored"].toBool());
        QVERIFY(db.setMeta("import.sleep", 1));
        QVERIFY(!loader.forDate(other)["stored"].toBool());
    }

    // ---- workouts and days of health.db ----
    void theWorkoutLoaderReadsHealthDb()
    {
        WorkoutLoader loader;
        QVERIFY(loader.recent(3).isEmpty()); // no database yet
        QVERIFY(loader.last().isEmpty());
        QVERIFY(!QFile::exists(healthDbPath())); // and a reader does not make one
        const QDate d = day();
        HealthDb db(healthDbPath());
        WorkoutRecord w;
        w.startMs = ms(d, 7, 0);
        w.endMs = ms(d, 7, 40);
        w.activeS = 2300;
        w.type = "walk";
        w.distanceM = 3100;
        w.kcal = 190;
        w.importedFrom = "exercise/x.log";
        QVERIFY(db.importWorkout(w));
        const qint64 on = db.beginWorkout(ms(d, 18, 0), "bike", "auto", false);
        QVERIFY(on > 0);
        const QVariantList list = loader.workouts(d, d);
        QCOMPARE(list.size(), 2);
        QCOMPARE(list[0].toMap()["id"].toLongLong(), on); // newest first
        QVERIFY(!list[0].toMap()["ended"].toBool());
        QCOMPARE(list[0].toMap()["source"].toString(), QString("auto"));
        const QVariantMap walk = list[1].toMap();
        QCOMPARE(walk["type"].toString(), QString("walk"));
        QCOMPARE(walk["activeS"].toInt(), 2300);
        QCOMPARE(walk["distanceM"].toDouble(), 3100.0);
        QVERIFY(walk["imported"].toBool());
        QCOMPARE(loader.last()["type"].toString(), QString("walk")); // the newest finished one
        QCOMPARE(loader.workouts(d.addDays(1), d.addDays(1)).size(), 0);
        QCOMPARE(loader.workouts(d, d.addDays(-1)).size(), 0);
        QVERIFY(loader.workout(999).isEmpty());
        QCOMPARE(loader.seq(), (qlonglong)db.seq());
    }

    void aDaysRowIsReadBack()
    {
        HealthMetricsLoader loader;
        QVERIFY(loader.daily(day()).isEmpty());
        HealthDb db(healthDbPath());
        DailyTotals t;
        t.steps = 9100;
        t.kcal = 2300.5;
        t.distanceM = 6600;
        t.floors = 6;
        t.azm = 31;
        t.hoursMet = 8;
        QVERIFY(db.setDailyTotals(day(), t, ms(QDate::currentDate(), 0, 20)));
        const QVariantMap m = loader.daily(day());
        QCOMPARE(m["date"].toDate(), day());
        QVERIFY(m["closed"].toBool());
        QCOMPARE(m["steps"].toInt(), 9100);
        QCOMPARE(m["kcal"].toDouble(), 2300.5);
        QCOMPARE(m["floors"].toInt(), 6);
        QCOMPARE(m["azm"].toInt(), 31);
        QCOMPARE(m["hoursMet"].toInt(), 8);
        QCOMPARE(m["closedMs"].toLongLong(), ms(QDate::currentDate(), 0, 20));
    }

    void theEnergyFormulaIsTheOneOfTheHealthNumbers()
    {
        profileMale175();
        HealthMetricsLoader loader;
        const HealthProfile p = HealthProfile::load();
        Minute walking;
        walking.steps = 110;
        Minute hard;
        hard.steps = 150;
        hard.hr = 160;
        hard.hrCount = 1;
        QCOMPARE(loader.minuteKcal(110, 0), activeKcalForMinute(walking, p, 60));
        QCOMPARE(loader.minuteKcal(150, 160), activeKcalForMinute(hard, p, 60));
        QCOMPARE(loader.minuteKcal(0, 0), 0.0);
        QCOMPARE(loader.restingKcal(3600000), bmrKcalPerDay(p) * 3600000 / 86400000.0);
        QCOMPARE(loader.restingKcal(-5), 0.0);
        // a workout's energy, minute by minute, is energyKcal() of the same minutes
        MinuteSeries series;
        const qint64 t0 = ms(day(), 10, 0);
        for (int i = 0; i < 30; i++) {
            series.addSteps(t0 + i * 60000LL + 1000, 150);
            series.addHr(t0 + i * 60000LL + 2000, 160);
        }
        double sum = loader.restingKcal(30 * 60000.0);
        for (int i = 0; i < 30; i++)
            sum += loader.minuteKcal(150, 160);
        QVERIFY(qAbs(sum - energyKcal(series, t0, t0 + 30 * 60000LL, p, 60)) < 1e-9);
    }

    // The numbers of the neutral profile (170 cm, 70 kg, 30 years, no gender, resting 60): the same literals are in
    // the Exercise app's tests/tst_energy.qml, so its test double of the formula is this one
    void theEnergyNumbersOfTheNeutralProfile()
    {
        HealthMetricsLoader loader;
        QVERIFY(qAbs(loader.minuteKcal(100, 0) - 2.4633) < 1e-4);   // walking: 0.5 kcal/kg/km, stride 0.7038 m
        QVERIFY(qAbs(loader.minuteKcal(150, 0) - 7.3899) < 1e-4);   // running (140 a minute and up): 1.0
        QVERIFY(qAbs(loader.minuteKcal(0, 150) - 10.8323) < 1e-4);  // vigorous: gross 11.8979 less resting 1.0656
        QVERIFY(qAbs(loader.minuteKcal(0, 120) - 6.9672) < 1e-4);   // moderate
        QCOMPARE(loader.minuteKcal(0, 100), 0.0);                     // light: nothing above resting
        QVERIFY(qAbs(loader.minuteKcal(150, 150) - 10.8323) < 1e-4); // the larger of the two
        QVERIFY(qAbs(loader.minuteKcal(150, 100) - 7.3899) < 1e-4);
        QVERIFY(qAbs(loader.restingKcal(60000) - 1.065625) < 1e-6);  // 1534.5 kcal a day
    }

    // R23-B (p-exercise WO-8): the Exercise summary's Cardio load card (stock's CL section, D/tqb.java, D/ymq.java
    // case 1: the workout's own load, WHS's oem.workout.cardio_load) adds up the load of each minute of the workout
    // with the formula of the day's cardio load: the same profile and resting rate as minuteKcal()
    void theCardioLoadFormulaIsTheOneOfTheHealthNumbers()
    {
        profileMale175();
        HealthMetricsLoader loader;
        const HealthProfile p = HealthProfile::load();
        QCOMPARE(loader.minuteCardioLoad(150), trimpForMinute(150, p.maxHr(), 60, p.sex));
        QCOMPARE(loader.minuteCardioLoad(185), trimpForMinute(185, p.maxHr(), 60, p.sex));
        QVERIFY(loader.minuteCardioLoad(150) > 0);
        QCOMPARE(loader.minuteCardioLoad(0), 0.0);
        QCOMPARE(loader.minuteCardioLoad(-3), 0.0);
        // a workout's load, minute by minute, is cardioLoad() of the same minutes (the day's own number)
        MinuteSeries series;
        const qint64 t0 = ms(day(), 10, 0);
        for (int i = 0; i < 30; i++)
            series.addHr(t0 + i * 60000LL + 2000, i < 10 ? 120 : 150);
        double sum = 0;
        for (int i = 0; i < 30; i++)
            sum += loader.minuteCardioLoad(i < 10 ? 120 : 150);
        const qint64 m0 = MinuteSeries::minuteOf(t0);
        QVERIFY(qAbs(sum - cardioLoad(series, m0, m0 + 30, p, 60)) < 1e-9);
    }

    // The cardio load numbers of the neutral profile (max 190, resting 60, no gender: the mean of the two curves),
    // as theEnergyNumbersOfTheNeutralProfile: the same literals are in the Exercise app's tests/tst_r23b_summary.qml,
    // so its test double of the formula is this one
    void theCardioLoadNumbersOfTheNeutralProfile()
    {
        HealthMetricsLoader loader;
        QCOMPARE(loader.minuteCardioLoad(98), 0.0);                    // under 30 % of the reserve: daily living
        QVERIFY(qAbs(loader.minuteCardioLoad(100) - 0.398940) < 1e-6);
        QVERIFY(qAbs(loader.minuteCardioLoad(120) - 0.787230) < 1e-6);
        QVERIFY(qAbs(loader.minuteCardioLoad(150) - 1.782976) < 1e-6);
        QVERIFY(qAbs(loader.minuteCardioLoad(250) - 7.673472) < 1e-6); // the reserve counts up to 120 %
    }

    // the formula's profile and resting rate are taken once a minute, and again when the daemon wrote
    void theEnergyContextIsTakenAgainAfterADaemonWrite()
    {
        HealthMetricsLoader loader;
        const double neutral = loader.restingKcal(3600000);
        profileMale175();
        QCOMPARE(loader.restingKcal(3600000), neutral);
        QVERIFY(QMetaObject::invokeMethod(&loader, "onHealthChanged", Q_ARG(qlonglong, 7)));
        QCOMPARE(loader.restingKcal(3600000), bmrKcalPerDay(HealthProfile::load()) * 3600000 / 86400000.0);
        QVERIFY(loader.restingKcal(3600000) != neutral);
    }

    void theLoadersReadAgainWhenTheDaemonWrites()
    {
        SleepDataLoader sleep;
        HealthMetricsLoader metrics;
        WorkoutLoader workouts;
        QSignalSpy s1(&sleep, &SleepDataLoader::dataChanged);
        QSignalSpy s2(&metrics, &HealthMetricsLoader::dataChanged);
        QSignalSpy s3(&workouts, &WorkoutLoader::dataChanged);
        QDBusMessage signal = QDBusMessage::createSignal("/org/asteroid/sensorlogd/logger",
                                                         "org.asteroid.sensorlogd.logger", "HealthChanged");
        signal << qlonglong(7);
        QVERIFY(QDBusConnection::sessionBus().send(signal));
        QTRY_COMPARE(s1.count(), 1);
        QTRY_COMPARE(s2.count(), 1);
        QTRY_COMPARE(s3.count(), 1);
    }

    void lastNightIsTodaysOrYesterdays()
    {
        SleepDataLoader loader;
        QVERIFY(!loader.lastNight()["valid"].toBool()); // "No recent data. Wear your watch to sleep."
        const QDate yesterday = QDate::currentDate().addDays(-1);
        addHeart(yesterday.addDays(-1), 23, 0, 400, 56);
        const QVariantMap n = loader.lastNight();
        QVERIFY(n["valid"].toBool());
        QCOMPARE(n["wakeDate"].toDate(), yesterday);
        addHeart(QDate::currentDate().addDays(-1), 23, 0, 300, 56);
        QCOMPARE(loader.lastNight()["wakeDate"].toDate(), QDate::currentDate()); // today's night first
    }

    // ---- the settings ----
    void theStepGoalIsTheOneDconfKey()
    {
        LoggerSettings s;
        QSignalSpy changed(&s, &LoggerSettings::stepGoalChanged);
        QCOMPARE(s.getStepGoalTarget(), 10000);
        QVERIFY(s.getStepGoalEnabled()); // there is no switch: always on
        s.setStepGoalEnabled(false);
        QVERIFY(s.getStepGoalEnabled());
        s.setStepGoalTarget(12000);
        QCOMPARE(MGConfItem::testValue("/org/asteroidos/ux/steps-goal").toInt(), 12000);
        QCOMPARE(s.getStepGoalTarget(), 12000);
        QVERIFY(changed.count() >= 1);
        s.setStepGoalTarget(0); // not a goal
        QCOMPARE(s.getStepGoalTarget(), 12000);
        // the old goal0 keys are not read any more
        testenv::setSetting("stepCounter/goal0/target", 5000);
        QCOMPARE(s.getStepGoalTarget(), 12000);
        // the same value as the tile and the complications read
        HealthMetricsLoader loader;
        QCOMPARE(loader.stepGoal(), 12000);
    }

    void theHealthSettingsHaveStocksDefaults()
    {
        LoggerSettings s;
        QVERIFY(!s.getRemindersEnabled()); // off by default, as stock
        QCOMPARE(s.getRemindersStartHour(), 9);
        QCOMPARE(s.getRemindersEndHour(), 18);
        QCOMPARE(s.getRemindersDays(), 127);
        QVERIFY(s.getHrAlertHighEnabled()); // on by default
        QVERIFY(s.getHrAlertLowEnabled());
        QCOMPARE(s.getHrAlertHighBpm(), 0); // automatic
        QCOMPARE(s.getHrAlertLowBpm(), 0);
        QVERIFY(s.getAutoStartEnabled());
        QVERIFY(s.getAutoStopEnabled());
    }

    void aHealthSettingIsWrittenAndTheDaemonToldOnce()
    {
        LoggerSettings s;
        QSignalSpy changed(&s, &LoggerSettings::healthChanged);
        s.setRemindersEnabled(true);
        QTRY_COMPARE(daemon.healthCalls, 1);
        QCOMPARE(testenv::setting("reminders/enabled").toBool(), true);
        QCOMPARE(changed.count(), 1);
        s.setRemindersEnabled(true); // no change: nobody is told
        QTest::qWait(100);
        QCOMPARE(daemon.healthCalls, 1);
        s.setRemindersStartHour(30);
        s.setRemindersEndHour(0);
        s.setRemindersDays(0xff);
        s.setHrAlertHighEnabled(false);
        s.setHrAlertHighBpm(130);
        s.setHrAlertLowEnabled(false);
        s.setHrAlertLowBpm(45);
        s.setAutoStartEnabled(false);
        s.setAutoStopEnabled(false);
        QTRY_COMPARE(daemon.healthCalls, 10);
        QCOMPARE(testenv::setting("reminders/startHour").toInt(), 23); // clamped
        QCOMPARE(testenv::setting("reminders/endHour").toInt(), 1);
        QCOMPARE(testenv::setting("reminders/days").toInt(), 127);
        QCOMPARE(testenv::setting("hrAlerts/highEnabled").toBool(), false);
        QCOMPARE(testenv::setting("hrAlerts/highBpm").toInt(), 130);
        QCOMPARE(testenv::setting("hrAlerts/lowEnabled").toBool(), false);
        QCOMPARE(testenv::setting("hrAlerts/lowBpm").toInt(), 45);
        QCOMPARE(testenv::setting("autoExercise/start").toBool(), false);
        QCOMPARE(testenv::setting("autoExercise/stop").toBool(), false);
        QCOMPARE(s.getHrAlertHighBpm(), 130);
        QVERIFY(!s.getAutoStartEnabled());
    }

    void theExerciseAppTellsTheDaemonAboutAWorkout()
    {
        LoggerSettings s;
        s.setWorkoutActive(true);
        s.setWorkoutActive(false);
        QTRY_COMPARE(daemon.workouts.size(), 2);
        QCOMPARE(daemon.workouts, QList<bool>({true, false}));
    }
};

SENSORLOGD_TEST_MAIN(TestHealthLoaders)
#include "tst_healthloaders.moc"
