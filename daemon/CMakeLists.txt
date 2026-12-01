add_executable(
    sensorlogd
    sensorlogd.cpp
    logger.cpp
    logger.h
    sensorPlugins/stepCounter.cpp
    sensorPlugins/stepCounter.h
    sensorPlugins/heartrateSensor.cpp
    sensorPlugins/heartrateSensor.h
    sensorPlugins/heartrateDb.cpp
    sensorPlugins/heartrateDb.h
    sensorPlugins/barometerSensor.cpp
    sensorPlugins/barometerSensor.h
    sensorPlugins/activityStreams.cpp
    sensorPlugins/activityStreams.h
    sensorPlugins/offBody.cpp
    sensorPlugins/offBody.h
    sensorPlugins/skinTempSensor.cpp
    sensorPlugins/skinTempSensor.h
    sensorPlugins/sampleTime.h
    healthMonitor.cpp
    healthMonitor.h
    healthNotifier.cpp
    healthNotifier.h
    healthLanguage.cpp
    healthLanguage.h
    eoscatalogues.h
    healthWake.h
    keepaliveWake.cpp
    keepaliveWake.h
    ${HEALTH_METRICS_SOURCES}
    ../common.cpp
    ../common.h
)

set_target_properties(sensorlogd PROPERTIES AUTOMOC ON)
target_link_libraries(
    sensorlogd
    PRIVATE
        Qt::Core
        Qt::DBus
        Qt::Qml
        Qt::Sensors
        ${mlite6_LIBRARIES}
        ${sqlite3_LIBRARIES}
        ${keepalive_LIBRARIES}
        ${icu_LIBRARIES}
)
target_include_directories(sensorlogd PRIVATE ${mlite6_INCLUDE_DIRS} ${sqlite3_INCLUDE_DIRS} ${icu_INCLUDE_DIRS})
install(TARGETS sensorlogd DESTINATION bin)
install(
    FILES systemd/asteroid-sensorlogd.service
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/systemd/user
)
