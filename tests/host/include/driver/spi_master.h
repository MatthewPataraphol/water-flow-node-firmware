#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct host_spi_device *spi_device_handle_t;
typedef int spi_host_device_t;
#define SPI2_HOST 1
#define SPI_DMA_DISABLED 0
#define SPI_TRANS_USE_TXDATA 4
typedef struct {
    int mosi_io_num, miso_io_num, sclk_io_num, quadwp_io_num, quadhd_io_num, max_transfer_sz;
} spi_bus_config_t;
typedef struct {
    int clock_speed_hz, mode, command_bits, spics_io_num, queue_size;
} spi_device_interface_config_t;
typedef struct {
    uint16_t cmd;
    size_t length;
    unsigned flags;
    const void *tx_buffer;
    void *rx_buffer;
    uint8_t tx_data[4];
} spi_transaction_t;
esp_err_t spi_bus_initialize(spi_host_device_t, const spi_bus_config_t *, int);
esp_err_t spi_bus_free(spi_host_device_t);
esp_err_t spi_bus_add_device(spi_host_device_t, const spi_device_interface_config_t *, spi_device_handle_t *);
esp_err_t spi_bus_remove_device(spi_device_handle_t);
esp_err_t spi_device_transmit(spi_device_handle_t, spi_transaction_t *);
esp_err_t spi_device_polling_transmit(spi_device_handle_t, spi_transaction_t *);
esp_err_t spi_device_acquire_bus(spi_device_handle_t, uint32_t);
void spi_device_release_bus(spi_device_handle_t);
