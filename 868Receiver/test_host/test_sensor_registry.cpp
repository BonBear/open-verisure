/**
 * @file test_sensor_registry.cpp
 * @brief Host unit tests of sensor_registry.cpp: registration, updates, temperature caching,
 *        lookup/bounds checks, and the MAX_SENSORS capacity limit.
 *
 *        sensor_registry.cpp is compiled directly into this file (unchanged) with prefixed symbols
 *        so it does not collide with the small stand-ins in test_mqtt.cpp.
 */

#define sensorRegistryInit sr_sensorRegistryInit
#define sensorRegistryUpdate sr_sensorRegistryUpdate
#define sensorRegistryGetCount sr_sensorRegistryGetCount
#define sensorRegistryGetByIndex sr_sensorRegistryGetByIndex
#define sensorRegistryFind sr_sensorRegistryFind

#include "test.h"
#include "sensor_registry.cpp"
#include <stdio.h>

static VerisureTelemetry makeTelem(const char* id, bool valid = true, bool hasTemp = false,
                                   float tempC = 0.0f, uint16_t battMv = 3000) {
    VerisureTelemetry t = {};
    t.valid = valid;
    if (id) {
        size_t n = strlen(id);
        if (n >= sizeof(t.deviceId)) n = sizeof(t.deviceId) - 1;
        memcpy(t.deviceId, id, n);
        t.deviceId[n] = '\0';
    }
    t.hasTemp = hasTemp;
    t.tempC = tempC;
    t.batteryMv = battMv;
    return t;
}

TEST(sensor_registry_init_and_invalid_ignored) {
    sensorRegistryInit();
    CHECK_EQ(sensorRegistryGetCount(), 0);
    CHECK(sensorRegistryGetByIndex(0) == nullptr);
    CHECK(sensorRegistryGetByIndex(-1) == nullptr);
    CHECK(sensorRegistryFind(nullptr) == nullptr);
    CHECK(sensorRegistryFind("2JHL2KMX") == nullptr);

    VerisureTelemetry bad = makeTelem("2JHL2KMX", false);
    sensorRegistryUpdate(bad);
    CHECK_EQ(sensorRegistryGetCount(), 0);
    CHECK(sensorRegistryFind("2JHL2KMX") == nullptr);
}

TEST(sensor_registry_insert_update_and_temp_cache) {
    sensorRegistryInit();
    hostSetMillis(1000);

    // First packet: no temperature yet
    sensorRegistryUpdate(makeTelem("2JHL2KMX", true, false, 0.0f, 3050));
    CHECK_EQ(sensorRegistryGetCount(), 1);
    const SensorRecord* rec = sensorRegistryFind("2JHL2KMX");
    CHECK(rec != nullptr);
    CHECK(rec == sensorRegistryGetByIndex(0));
    CHECK(rec->active);
    CHECK_EQ(rec->firstSeenMs, 1000UL);
    CHECK_EQ(rec->lastSeenMs, 1000UL);
    CHECK_EQ(rec->packetCount, 1U);
    CHECK(!rec->hasTemp);
    CHECK_EQ(rec->lastTelem.batteryMv, 3050U);

    // Second packet: carries temperature -> cached, firstSeenMs preserved
    hostAdvanceMillis(5000);
    sensorRegistryUpdate(makeTelem("2JHL2KMX", true, true, 21.5f, 3040));
    CHECK_EQ(sensorRegistryGetCount(), 1);
    rec = sensorRegistryFind("2JHL2KMX");
    CHECK(rec != nullptr);
    CHECK_EQ(rec->firstSeenMs, 1000UL);
    CHECK_EQ(rec->lastSeenMs, 6000UL);
    CHECK_EQ(rec->packetCount, 2U);
    CHECK(rec->hasTemp);
    CHECK(rec->tempC > 21.4f && rec->tempC < 21.6f);
    CHECK_EQ(rec->lastTelem.batteryMv, 3040U);

    // Third packet: no temperature -> previously cached temperature is preserved
    hostAdvanceMillis(2500);
    sensorRegistryUpdate(makeTelem("2JHL2KMX", true, false, 0.0f, 3030));
    rec = sensorRegistryFind("2JHL2KMX");
    CHECK(rec != nullptr);
    CHECK_EQ(rec->firstSeenMs, 1000UL);
    CHECK_EQ(rec->lastSeenMs, 8500UL);
    CHECK_EQ(rec->packetCount, 3U);
    CHECK(rec->hasTemp);
    CHECK(rec->tempC > 21.4f && rec->tempC < 21.6f);
    CHECK_EQ(rec->lastTelem.batteryMv, 3030U);

    // Fourth packet: newer temperature -> overwrites cached value
    hostAdvanceMillis(1500);
    sensorRegistryUpdate(makeTelem("2JHL2KMX", true, true, 19.25f, 3020));
    rec = sensorRegistryFind("2JHL2KMX");
    CHECK(rec != nullptr);
    CHECK_EQ(rec->packetCount, 4U);
    CHECK(rec->hasTemp);
    CHECK(rec->tempC > 19.2f && rec->tempC < 19.3f);
}

TEST(sensor_registry_capacity_and_bounds) {
    sensorRegistryInit();
    hostSetMillis(100);

    char id[16];
    for (unsigned i = 0; i < MAX_SENSORS; i++) {
        snprintf(id, sizeof(id), "DEV%05u", i);
        hostAdvanceMillis(10);
        sensorRegistryUpdate(makeTelem(id, true, true, 20.0f + (float)i, (uint16_t)(2900 + i)));
    }
    CHECK_EQ(sensorRegistryGetCount(), MAX_SENSORS);
    CHECK(sensorRegistryGetByIndex(-1) == nullptr);
    CHECK(sensorRegistryGetByIndex(MAX_SENSORS) == nullptr);

    // One more new sensor beyond MAX_SENSORS must be ignored
    hostAdvanceMillis(50);
    sensorRegistryUpdate(makeTelem("OVERFLOW", true, true, 99.0f, 3100));
    CHECK_EQ(sensorRegistryGetCount(), MAX_SENSORS);
    CHECK(sensorRegistryFind("OVERFLOW") == nullptr);

    // Existing sensors can still be updated when the table is full
    hostAdvanceMillis(50);
    sensorRegistryUpdate(makeTelem("DEV00000", true, false, 0.0f, 2800));
    const SensorRecord* first = sensorRegistryFind("DEV00000");
    CHECK(first != nullptr);
    CHECK_EQ(first->packetCount, 2U);
    CHECK_EQ(first->lastTelem.batteryMv, 2800U);
    CHECK(first->hasTemp);
    CHECK(first->tempC > 19.9f && first->tempC < 20.1f);

    // Init clears all state cleanly
    sensorRegistryInit();
    CHECK_EQ(sensorRegistryGetCount(), 0);
    CHECK(sensorRegistryFind("DEV00000") == nullptr);
}
