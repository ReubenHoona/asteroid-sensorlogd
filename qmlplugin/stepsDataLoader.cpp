/*
 * Copyright (C) 2023 Arseniy Movshev <dodoradio@outlook.com>
 * This file is part of sensorlogd, a sensor logger for the AsteroidOS smartwatch OS.
 *
 * sensorlogd is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.
 * sensorlogd is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include <QDebug>
#include <QFile>
#include <QTextStream>
#include <QDate>
#include <QSettings>
#include <QDBusInterface>
#include <QPointF>
#include <QFileSystemWatcher>

#include <QtSensors/QStepCounterSensor>

#include "stepsDataLoader.h"
#include "../common.h"

StepsDataLoader::StepsDataLoader() : QObject()
{
    m_stepcounterSensor = new QStepCounterSensor(this);
    m_stepcounterSensor->start();
    connect(m_stepcounterSensor,SIGNAL(readingChanged()),this,SIGNAL(todayTotalChanged()));
    m_iface = new QDBusInterface("org.asteroid.sensorlogd.logger","/org/asteroid/sensorlogd/logger","", QDBusConnection::sessionBus(), this);
    if (!m_iface->isValid()) {
        qDebug()<<"interface is not valid";
    } else {
        qDebug()<<"interface is valid";
    }
    m_fileWatcher = new QFileSystemWatcher();
    m_fileWatcher->addPath(sensorDirPath("stepCounter"));
    QObject::connect(m_fileWatcher,SIGNAL(directoryChanged(const QString)),this,SIGNAL(dataChanged()));
    QObject::connect(m_fileWatcher,SIGNAL(fileChanged(const QString)),this,SIGNAL(dataChanged()));
}

int StepsDataLoader::getTodayTotal() {
    QSettings settings("asteroid", "sensorlogd");
    // no reading before the sensor is connected (reading() is null until then)
    QStepCounterReading *reading = m_stepcounterSensor->reading();
    int steps = reading ? (int)reading->steps() : 0;
    if (steps < 1) {
        return getTotalForDate(QDate::currentDate());
    }
    const QDate today = QDate::currentDate();
    int offset = settings.value("StepCounterPrivate/stepsOffset", 0).toInt();
    // The offset is where the count of offsetDay started on the counter. After midnight, until the daemon starts
    // the new day (its first step reading of the day), it is still the earlier day's: today's count starts at that
    // day's last count, as the daemon's settleOffset() takes it.
    const QDate offsetDay = QDate::fromString(settings.value("StepCounterPrivate/offsetDay").toString(), Qt::ISODate);
    if (offsetDay.isValid() && offsetDay < today)
        offset += getTotalForDate(offsetDay);
    steps -= offset;
    int logged = getTotalForDate(today);
    return steps < logged ? logged : steps; // a stale offset (counter restarted) gives less than what was logged
}

int StepsDataLoader::getTotalForDate(QDate date) { // This is obvious garbage. This should really be abstracted and cached, so that every page doesn't have to reload the file from scratch.
    // The intention is to also add graph functionality at some point. The graph will be simplifying the data before loading it in - it would be worth caching the simplified data when it comes to that as well.

    // the last record of the day is that day's total
    QList<QPointF> records = getRawDataForDate(date);
    return records.isEmpty() ? 0 : qMax(0, (int)records.last().y());
}

QVariant StepsDataLoader::getTodayData() {
    return getDataForDate(QDate::currentDate());
}

QVariant StepsDataLoader::getDataForDate(QDate date) {
    return QVariant::fromValue(getRawDataForDate(date));
}

QList<QPointF> StepsDataLoader::getRawDataForDate(QDate date) {
    QString path = fileNameForDate(date, "stepCounter");
    if (QFile::exists(path) && !m_fileWatcher->files().contains(path))
        m_fileWatcher->addPath(path);
    return readDayRecords(path);
}

QVariant StepsDataLoader::getDataFromTo(QDate date1, QDate date2) {
    QList<QPointF> filedata;
    if (date1 > date2) {
        QDate temp = date1;
        date1 = date2;
        date2 = temp;
    }
    for (QDate i = date1; i <= date2; i = i.addDays(1)) {
        QList<QPointF> data = getRawDataForDate(i);
        if (filedata.count() == 0) {
            filedata = data;
        } else {
            filedata += data;
        }
    }
    return QVariant::fromValue(filedata);
}

void StepsDataLoader::triggerDaemonRecording() {
    m_iface->call("triggerRecording");
}
