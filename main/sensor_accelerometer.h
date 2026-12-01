#pragma once

#include "esp_err.h"

// Starts native IIS3DWB acquisition/recovery. Missing hardware is retried
// asynchronously; networking and stored-event replay remain independent.
esp_err_t sensor_accelerometer_start(void);
