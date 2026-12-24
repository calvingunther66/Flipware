#pragma once

typedef enum {
    LocaleMeasurementUnitsMetric,
    LocaleMeasurementUnitsImperial,
} LocaleMeasurementUnits;

LocaleMeasurementUnits locale_get_measurement_unit(void);
float locale_celsius_to_fahrenheit(float temp_c);
