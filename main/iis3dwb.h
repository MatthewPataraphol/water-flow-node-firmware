#pragma once

#include <stdbool.h>
#include "driver/spi_master.h"
#include "esp_err.h"
#include "acquisition_timing.h"

typedef struct {
    int sck, mosi, miso, pipe_cs, reference_cs;
    bool dual;
} iis3dwb_pins_t;

typedef struct {
    spi_device_handle_t pipe, reference;
    bool initialized;
} iis3dwb_bus_t;

esp_err_t iis3dwb_validate_pins(const iis3dwb_pins_t *pins);
esp_err_t iis3dwb_open(iis3dwb_bus_t *bus, const iis3dwb_pins_t *pins, unsigned clock_hz);
void iis3dwb_close(iis3dwb_bus_t *bus);
// WHO_AM_I and critical registers checked at both ends of every window.
esp_err_t iis3dwb_check(spi_device_handle_t device);
// Requires fresh XYZ; rejects bus faults, missing data and full-scale clipping.
esp_err_t iis3dwb_read(spi_device_handle_t device, float xyz_g[3]);
// Same single task owns bus access and these counters; no hot-path mutex/queue.
void iis3dwb_set_timing_enabled(bool enabled);
acquisition_metric_t iis3dwb_transaction_timing(void);
