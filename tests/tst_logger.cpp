// Logger (daemon/logger.cpp) on a private D-Bus: dbus-run-session's bus serves as both the session and the system
// bus (DBUS_SYSTEM_BUS_ADDRESS is pointed at it), and a second connection of the test plays sensorfwd
// (com.nokia.SensorService), mce (com.nokia.mce, display_status_ind) and the health app (resetup /
// triggerRecording calls). Checked: the sensors are set up only once sensorfwd's service is there (the fix for the
// "no sensor manager yet" spin), the settings choose the sensors and their intervals, resetup() replaces the sensors
// instead of adding a second set, triggerRecording writes what the plugins hold, display on lets the batched plugins
// catch up (the step counter's day change once the hub's batch is in, the heart rate interval that is over, a
// barometer that did not start), display off puts the live heart rate readings into the database, and the boot id
// decides whether the step counter's stored offset is trusted.
// R22-C (c-health R2): brought up to the batched plugins (108b628): the plugins' sensors start once and stay on,
// there is no continuous heart rate mode and no record timer to compensate for suspend; the readings carry
// CLOCK_BOOTTIME time stamps as the hub's do.
#include <time.h>

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QFile>
#include <QRegularExpression>
#include <QTest>
#include <memory>

#include "peek.h"
#include "../daemon/sensorPlugins/sampleTime.h"
#include "testenv.h"

namespace {
const QString sensorfw = "com.nokia.SensorService";
const QString mce = "com.nokia.mce";
const QString loggerService = "org.asteroid.sensorlogd.logger";
const QString loggerPath = "/org/asteroid/sensorlogd/logger";

QString bootId()
{
    QFile f("/proc/sys/kernel/random/boot_id");
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return QString::fromUtf8(f.readAll()).trimmed();
}

// the CLOCK_BOOTTIME time stamp of a wall clock time, with the offset readingWallMs() keeps (sampleTime.h), so that a
// plugin reads back exactly that wall clock time (as tst_stepdays)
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

qint64 minutesAgo(int minutes) { return QDateTime::currentMSecsSinceEpoch() - minutes * 60000LL; }
}

class TestLogger : public QObject
{
    Q_OBJECT
    std::unique_ptr<Logger> logger;

    // the other programs on the bus: sensorfwd, mce, the health app
    QDBusConnection peer() { return QDBusConnection::connectToBus(QDBusConnection::SessionBus, "peer"); }

    void sensorfwUp(bool up)
    {
        if (up)
            QVERIFY(peer().registerService(sensorfw));
        else
            peer().unregisterService(sensorfw);
    }

    bool callLogger(const QString &method)
    {
        // asynchronous: the logger answers from this thread's event loop
        QDBusPendingCall call =
            peer().asyncCall(QDBusMessage::createMethodCall(loggerService, loggerPath, "", method));
        if (!QTest::qWaitFor([&] { return call.isFinished(); }, 5000))
            return false;
        if (call.isError())
            qWarning() << method << call.error().message();
        return !call.isError();
    }

    void display(const QString &state)
    {
        QDBusMessage signal = QDBusMessage::createSignal("/com/nokia/mce/signal", "com.nokia.mce.signal",
                                                         "display_status_ind");
        signal << state;
        QVERIFY(peer().send(signal));
    }

private slots:
    void initTestCase()
    {
        // never the machine's system bus: the test bus is both
        const QByteArray session = qgetenv("DBUS_SESSION_BUS_ADDRESS");
        QVERIFY2(!session.isEmpty(), "run the Logger test under dbus-run-session");
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", session);
        QVERIFY(QDBusConnection::sessionBus().isConnected());
        QVERIFY(QDBusConnection::systemBus().isConnected());
        QVERIFY(peer().isConnected());
        QVERIFY(peer().registerService(mce));
        QVERIFY(!bootId().isEmpty());
    }

    void init()
    {
        testenv::clean();
        sensorfwUp(false);
    }

    void cleanup() { logger.reset(); }

    void waitsForSensorfw()
    {
        logger.reset(new Logger());
        QVERIFY(QDBusConnection::sessionBus().interface()->isServiceRegistered(loggerService).value());
        QVERIFY(!logger->m_setupDone);
        QVERIFY(!logger->m_stepCounter && !logger->m_heartrateSensor && !logger->m_barometerSensor);
        // no sensor exists before sensorfwd is there, so none is stuck in "no sensor manager yet"
        QCOMPARE(FakeSensorBackend::created(QStepCounterSensor::sensorType), 0);
        // a resetup from the settings app while waiting changes nothing (setup() reads the settings later)
        QVERIFY(callLogger("resetup"));
        QVERIFY(!logger->m_setupDone);
        QVERIFY(callLogger("triggerRecording")); // and a recording request does not crash
        display("on");
        QTest::qWait(100);

        sensorfwUp(true);
        QTRY_VERIFY(logger->m_setupDone);
        QVERIFY(logger->m_stepCounter && logger->m_heartrateSensor && logger->m_barometerSensor);
        StepCounterPlugin *steps = logger->m_stepCounter;
        // sensorfwd restarting later is the backend's business: no second set-up
        sensorfwUp(false);
        sensorfwUp(true);
        QTest::qWait(200);
        QCOMPARE(logger->m_stepCounter, steps);
        QCOMPARE(logger->findChildren<StepCounterPlugin *>().size(), 1);
    }

    void setsUpAtOnceWhenSensorfwIsThere()
    {
        sensorfwUp(true);
        logger.reset(new Logger());
        QVERIFY(logger->m_setupDone);
        QVERIFY(logger->heartrateSensorEnabled && logger->stepCounterEnabled && logger->barometerEnabled);
        // the defaults: a heart rate record per 10 minutes at rest, the step count at least every 10 minutes, a
        // barometer record a minute (barometer/recordInterval)
        QCOMPARE(logger->m_heartrateSensor->m_interval, qint64(600000));
        QCOMPARE(logger->m_stepCounter->interval, qint64(600000));
        QCOMPARE(logger->m_barometerSensor->m_interval, qint64(60000));
        // the sensors are started once and stay on (the hub batches their readings)
        QVERIFY(FakeSensorBackend::last(QHrmSensor::sensorType)->running());
        QVERIFY(FakeSensorBackend::last(QStepCounterSensor::sensorType)->running());
        QVERIFY(FakeSensorBackend::last(QPressureSensor::sensorType)->running());
        QCOMPARE(FakeSensorBackend::last(QHrmSensor::sensorType)->starts(), 1);
    }

    void settingsChooseTheSensors()
    {
        testenv::setSetting("heartrateSensor/interval", 120000);
        testenv::setSetting("heartrateSensor/continuous", true); // no longer used: the heart rate is always measured
        testenv::setSetting("stepCounter/interval", 300000);
        testenv::setSetting("barometer/enabled", false);
        sensorfwUp(true);
        logger.reset(new Logger());
        QCOMPARE(logger->m_heartrateSensor->m_interval, qint64(120000));
        QVERIFY(FakeSensorBackend::last(QHrmSensor::sensorType)->running());
        QCOMPARE(logger->m_stepCounter->interval, qint64(300000));
        QVERIFY(!logger->barometerEnabled);
        QVERIFY(!logger->m_barometerSensor);
        QCOMPARE(FakeSensorBackend::created(QPressureSensor::sensorType), 0);
        // an interval under a minute is a minute (the plugins' floor)
        testenv::setSetting("heartrateSensor/interval", 1000);
        testenv::setSetting("stepCounter/interval", 1000);
        QVERIFY(callLogger("resetup"));
        QCOMPARE(logger->m_heartrateSensor->m_interval, qint64(60000));
        QCOMPARE(logger->m_stepCounter->interval, qint64(60000));
    }

    void allSensorsOff()
    {
        testenv::setSetting("heartrateSensor/enabled", false);
        testenv::setSetting("stepCounter/enabled", false);
        testenv::setSetting("barometer/enabled", false);
        sensorfwUp(true);
        logger.reset(new Logger());
        QVERIFY(logger->m_setupDone);
        QVERIFY(!logger->m_stepCounter && !logger->m_heartrateSensor && !logger->m_barometerSensor);
        QVERIFY(callLogger("triggerRecording"));
        display("on");
        display("off");
        QTest::qWait(100);
        QCOMPARE(FakeSensorBackend::created(QHrmSensor::sensorType), 0);
        QCOMPARE(FakeSensorBackend::created(QStepCounterSensor::sensorType), 0);
    }

    void resetupReplacesTheSensors()
    {
        sensorfwUp(true);
        logger.reset(new Logger());
        QVERIFY(logger->m_barometerSensor);
        // the settings app turns the barometer off and sets another heart rate interval, then calls resetup
        testenv::setSetting("barometer/enabled", false);
        testenv::setSetting("heartrateSensor/interval", 300000);
        QVERIFY(callLogger("resetup"));
        QCOMPARE(logger->findChildren<HeartrateSensorPlugin *>().size(), 1);
        QCOMPARE(logger->findChildren<StepCounterPlugin *>().size(), 1);
        QCOMPARE(logger->findChildren<BarometerSensorPlugin *>().size(), 0);
        QVERIFY(!logger->m_barometerSensor);
        QCOMPARE(logger->m_heartrateSensor->m_interval, qint64(300000));
        // the old heart rate sensor is gone with its plugin; the new one runs
        QCOMPARE(FakeSensorBackend::created(QHrmSensor::sensorType), 2);
        QVERIFY(FakeSensorBackend::last(QHrmSensor::sensorType)->running());
        QVERIFY(!FakeSensorBackend::last(QPressureSensor::sensorType)); // the barometer's sensor was destroyed
    }

    // the health app's triggerRecording: each plugin writes what it holds now (the open heart rate interval, the
    // step count not written yet, the barometer interval collected so far)
    void triggerRecordingOverDBus()
    {
        if (bootUsAt(minutesAgo(5)) <= 0)
            QSKIP("needs 5 minutes of CLOCK_BOOTTIME");
        sensorfwUp(true);
        logger.reset(new Logger());
        const QDate today = QDate::currentDate();
        FakeSensorBackend::last(QHrmSensor::sensorType)->pushHeartRate(70, QHrmSensor::AccuracyHigh, bootUsAt(minutesAgo(1)));
        FakeSensorBackend *steps = FakeSensorBackend::last(QStepCounterSensor::sensorType);
        steps->pushSteps(500, bootUsAt(minutesAgo(3)));  // the first reading: where the day's count starts
        steps->pushSteps(540, bootUsAt(minutesAgo(2)));
        FakeSensorBackend::last(QPressureSensor::sensorType)->pushPressure(101300, bootUsAt(minutesAgo(1)));
        QVERIFY(testenv::dayValues("heartrateMonitor", today).isEmpty());
        QVERIFY(callLogger("triggerRecording"));
        QCOMPARE(testenv::dayValues("heartrateMonitor", today), QStringList{"70"});
        QCOMPARE(testenv::dayValues("stepCounter", today).last(), QString("540"));
        QCOMPARE(testenv::dayValues("barometer-raw", today), QStringList{"101300"});
        // the sensors stay on
        QCOMPARE(FakeSensorBackend::last(QHrmSensor::sensorType)->starts(), 1);
        QVERIFY(FakeSensorBackend::last(QHrmSensor::sensorType)->running());
    }

    // display on: the system is awake anyway, the batched plugins catch up (no record timer to compensate for time in
    // suspend any more): a heart rate interval that is over is written, the step counter changes the day once the
    // hub's batch is in, a barometer that did not start is started; display off: the live heart rate readings go to
    // the database before the system may sleep
    void displayOnLetsThePluginsCatchUp()
    {
        if (bootUsAt(minutesAgo(40)) <= 0)
            QSKIP("needs 40 minutes of CLOCK_BOOTTIME");
        sensorfwUp(true);
        FakeSensorBackend::failStarts(QPressureSensor::sensorType, 1);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("barometer.*did not start"));
        logger.reset(new Logger());
        const QDate today = QDate::currentDate();
        HeartrateSensorPlugin *hr = logger->m_heartrateSensor;
        StepCounterPlugin *steps = logger->m_stepCounter;
        BarometerSensorPlugin *baro = logger->m_barometerSensor;

        // a live heart rate reading: held for the database, its interval open
        FakeSensorBackend::last(QHrmSensor::sensorType)->pushHeartRate(72, QHrmSensor::AccuracyHigh, bootUsAt(minutesAgo(0)));
        QCOMPARE(hr->m_pending.size(), 1);
        display("off");
        QTRY_COMPARE(hr->m_pending.size(), 0); // in the database now
        QVERIFY(testenv::dayValues("heartrateMonitor", today).isEmpty());

        // two readings of a 10-minute interval that ended at least 15 minutes ago (a batch), its end not seen yet
        hr->m_open = -1;
        hr->m_samples.clear();
        hr->m_lastLoggedMs = 0;
        const qint64 start = minutesAgo(25) / 600000 * 600000;
        const QDate hrDay = QDateTime::fromMSecsSinceEpoch(start).date();
        FakeSensorBackend::last(QHrmSensor::sensorType)->pushHeartRate(64, QHrmSensor::AccuracyHigh, bootUsAt(start + 60000));
        FakeSensorBackend::last(QHrmSensor::sensorType)->pushHeartRate(66, QHrmSensor::AccuracyHigh, bootUsAt(start + 120000));
        hr->m_idleTimer->stop();
        QVERIFY(testenv::dayValues("heartrateMonitor", hrDay).isEmpty());

        // the step counter counted since yesterday (its offset is yesterday's)
        steps->m_offsetReady = true;
        steps->m_day = today.addDays(-1);
        steps->m_stepsOffset = 100;
        steps->m_lastRawSteps = 400;
        steps->saveOffset();

        // the barometer did not start; its retry is not due
        QVERIFY(!baro->barometerSensor->isActive());
        QVERIFY(baro->m_retryTimer->isActive());
        baro->m_retryTimer->stop();
        const int pressureSensors = FakeSensorBackend::created(QPressureSensor::sensorType);

        display("on");
        // the heart rate interval that is over: its record (the median of 64 and 66: the upper of the two)
        QTRY_COMPARE(testenv::dayValues("heartrateMonitor", hrDay), QStringList{"66"});
        // the step day changes, not at once but once the batch is in (nothing came: the last count)
        QTRY_VERIFY(steps->m_dayChangePending || steps->m_day == today);
        QTRY_COMPARE_WITH_TIMEOUT(steps->m_day, today, 6000);
        QCOMPARE(testenv::setting("StepCounterPrivate/stepsOffset").toInt(), 400);
        // the barometer is started again
        QTRY_COMPARE(FakeSensorBackend::created(QPressureSensor::sensorType), pressureSensors + 1);
        QVERIFY(baro->barometerSensor->isActive());
    }

    void bootIdDecidesFreshness()
    {
        sensorfwUp(true);
        logger.reset(new Logger());
        QVERIFY(logger->daemonFresh); // first start this boot
        QVERIFY(logger->m_stepCounter->m_daemonFresh);
        QCOMPARE(testenv::setting("lastBootId").toString(), bootId());
        logger.reset(); // the first one gives up its D-Bus object first
        logger.reset(new Logger());
        QVERIFY(!logger->daemonFresh); // restarted within the boot: the stored offset holds
        QVERIFY(logger->m_stepCounter->m_storedOffset);
        testenv::setSetting("lastBootId", "00000000-0000-0000-0000-000000000000");
        QVERIFY(callLogger("resetup"));
        QVERIFY(logger->daemonFresh);
    }
};

SENSORLOGD_TEST_MAIN(TestLogger)
#include "tst_logger.moc"
