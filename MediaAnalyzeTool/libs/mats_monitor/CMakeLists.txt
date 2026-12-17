# mats_monitor: alarm manager, alarm rules, heartbeat monitor, SNMP v2c trap sender/agent (own BER codec,
# no net-snmp), HTTP status server, monitoring engine and the embedded web dashboard. Depends on mats_core only (no Qt).
mats_add_library(mats_monitor
  SOURCES
    src/AlarmManager.cpp
    src/AlarmRules.cpp
    src/HeartbeatMonitor.cpp
    src/Ber.cpp
    src/Snmp.cpp
    src/SnmpAgent.cpp
    src/HttpStatusServer.cpp
    src/MonitorEngine.cpp
    src/WebDashboard.cpp
    src/WebDashboardAssets.cpp
  PUBLIC_DEPS mats::mats_core
)

mats_add_test(mats_monitor_tests
  SOURCES
    tests/alarm_tests.cpp
    tests/snmp_tests.cpp
    tests/engine_tests.cpp
    tests/dashboard_tests.cpp
  DEPS mats::mats_monitor)

if(TARGET mats_monitor)
  target_compile_definitions(mats_monitor PRIVATE MATS_VERSION_STRING="${PROJECT_VERSION}")
endif()
