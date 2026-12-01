#include "iis3dwb.h"
#include <stdint.h>
#include <string.h>
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define IIS_HOST SPI2_HOST
#define WHO_AM_I 0x0f
#define CTRL1_XL 0x10
#define CTRL3_C 0x12
#define CTRL4_C 0x13
#define CTRL6_C 0x15
#define CTRL8_XL 0x17
#define STATUS_REG 0x1e
#define OUTX_L_A 0x28
static const char *TAG = "iis3dwb";
static bool s_timing_enabled;
static acquisition_metric_t s_transactions;

void iis3dwb_set_timing_enabled(bool enabled)
{
    s_timing_enabled = enabled;
    s_transactions = (acquisition_metric_t){0};
}

acquisition_metric_t iis3dwb_transaction_timing(void) { return s_transactions; }

static esp_err_t transfer(spi_device_handle_t device, spi_transaction_t *transaction)
{
    int64_t started = s_timing_enabled ? esp_timer_get_time() : 0;
    // Short FIFO transfers, no DMA bounce allocation, ISR queue or context switch.
    esp_err_t err = spi_device_polling_transmit(device, transaction);
    if (s_timing_enabled) acquisition_metric_add(&s_transactions, (uint64_t)(esp_timer_get_time() - started));
    return err;
}

static bool header_pin(int pin)
{
    // Feather V2 exposed headers only. Exclude onboard NeoPixel/power, battery
    // ADC35, button38, LED13, and GPIO12 (flash-voltage boot strap).
    const int pins[] = {4, 5, 7, 8, 14, 15, 19, 20, 21, 22, 25, 26, 27, 32, 33, 34, 36, 37, 39};
    for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        if (pin == pins[i]) return true;
    }
    return false;
}

esp_err_t iis3dwb_validate_pins(const iis3dwb_pins_t *p)
{
    if (!p) return ESP_ERR_INVALID_ARG;
    const int pins[] = {p->sck, p->mosi, p->miso, p->pipe_cs, p->reference_cs};
    unsigned count = p->dual ? 5 : 4;
    for (unsigned i = 0; i < count; ++i) {
        if (!header_pin(pins[i]) || !board_sensor_gpio_valid(pins[i], i != 2)) return ESP_ERR_INVALID_ARG;
        for (unsigned j = 0; j < i; ++j) {
            if (pins[i] == pins[j]) return ESP_ERR_INVALID_ARG;
        }
    }
    return ESP_OK;
}

static esp_err_t read_bytes(spi_device_handle_t device, uint8_t reg, uint8_t *data, size_t n)
{
    spi_transaction_t t = {.cmd = reg | 0x80, .length = n * 8, .rx_buffer = data};
    return transfer(device, &t);
}

static esp_err_t write_reg(spi_device_handle_t device, uint8_t reg, uint8_t value)
{
    spi_transaction_t t = {.cmd = reg & 0x7f, .length = 8,
                          .flags = SPI_TRANS_USE_TXDATA, .tx_data = {value}};
    return transfer(device, &t);
}

esp_err_t iis3dwb_check(spi_device_handle_t device)
{
    if (!device) return ESP_ERR_INVALID_ARG;
    const uint8_t regs[] = {WHO_AM_I, CTRL1_XL, CTRL3_C, CTRL4_C, CTRL6_C, CTRL8_XL};
    const uint8_t values[] = {0x7b, 0xa2, 0x44, 0x04, 0x00, 0x40};
    for (unsigned i = 0; i < sizeof(regs); ++i) {
        uint8_t actual;
        esp_err_t err = read_bytes(device, regs[i], &actual, 1);
        if (err != ESP_OK) return err;
        if (actual != values[i]) return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

static esp_err_t configure(spi_device_handle_t device, const char *name)
{
    uint8_t id;
    esp_err_t err = read_bytes(device, WHO_AM_I, &id, 1);
    if (err != ESP_OK) return err;
    ESP_LOGI(TAG, "%s WHO_AM_I=0x%02x (expected 0x7b)", name, id);
    if (id != 0x7b) return ESP_ERR_INVALID_RESPONSE;
    err = write_reg(device, CTRL3_C, 0x01); // Software sensor reset only; never touches ESP/NVS.
    if (err != ESP_OK) return err;
    bool reset_done = false;
    for (unsigned i = 0; i < 20; ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
        uint8_t ctrl;
        err = read_bytes(device, CTRL3_C, &ctrl, 1);
        if (err != ESP_OK) return err;
        if (!(ctrl & 1)) { reset_done = true; break; }
    }
    if (!reset_done) return ESP_ERR_TIMEOUT;
    const uint8_t regs[] = {CTRL3_C, CTRL4_C, CTRL6_C, CTRL8_XL, CTRL1_XL};
    // Datasheet DS12569 Rev8: BDU+IF_INC, disable I2C, XYZ, LPF2 ODR/20,
    // XL_EN=101, +/-2g, LPF2 enabled. Native ODR is fixed ~26.667 kHz.
    const uint8_t values[] = {0x44, 0x04, 0x00, 0x40, 0xa2};
    for (unsigned i = 0; i < sizeof(regs); ++i) {
        err = write_reg(device, regs[i], values[i]);
        if (err != ESP_OK) return err;
    }
    vTaskDelay(pdMS_TO_TICKS(200)); // Filter settling, matching the reference wait.
    return iis3dwb_check(device);
}

void iis3dwb_close(iis3dwb_bus_t *bus)
{
    if (!bus) return;
    if (bus->reference) spi_bus_remove_device(bus->reference);
    if (bus->pipe) spi_bus_remove_device(bus->pipe);
    if (bus->initialized) spi_bus_free(IIS_HOST);
    *bus = (iis3dwb_bus_t){0};
}

esp_err_t iis3dwb_open(iis3dwb_bus_t *bus, const iis3dwb_pins_t *pins, unsigned clock_hz)
{
    if (!bus || bus->initialized || iis3dwb_validate_pins(pins) != ESP_OK ||
        clock_hz < 1000000 || clock_hz > 10000000) return ESP_ERR_INVALID_ARG;
    // Both CS lines idle high before any sensor sees a clock.
    gpio_config_t outputs = {.pin_bit_mask = (UINT64_C(1) << pins->pipe_cs) |
        (pins->dual ? UINT64_C(1) << pins->reference_cs : 0), .mode = GPIO_MODE_OUTPUT};
    esp_err_t err = gpio_config(&outputs);
    if (err != ESP_OK) return err;
    err = gpio_set_level(pins->pipe_cs, 1);
    if (err == ESP_OK && pins->dual) err = gpio_set_level(pins->reference_cs, 1);
    if (err != ESP_OK) return err;
    spi_bus_config_t config = {.mosi_io_num = pins->mosi, .miso_io_num = pins->miso,
        .sclk_io_num = pins->sck, .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 6};
    err = spi_bus_initialize(IIS_HOST, &config, SPI_DMA_DISABLED);
    if (err != ESP_OK) return err;
    bus->initialized = true;
    spi_device_interface_config_t device_config = {.clock_speed_hz = (int)clock_hz,
        .mode = 0, .command_bits = 8, .spics_io_num = pins->pipe_cs, .queue_size = 1};
    err = spi_bus_add_device(IIS_HOST, &device_config, &bus->pipe);
    if (err == ESP_OK && pins->dual) {
        device_config.spics_io_num = pins->reference_cs;
        err = spi_bus_add_device(IIS_HOST, &device_config, &bus->reference);
    }
    if (err == ESP_OK) err = configure(bus->pipe, "Pipe");
    if (err == ESP_OK && pins->dual) err = configure(bus->reference, "Reference");
    if (err != ESP_OK) iis3dwb_close(bus);
    return err;
}

static esp_err_t read_xyz(spi_device_handle_t device, float xyz[3])
{
    uint8_t status, raw[6];
    esp_err_t err = read_bytes(device, STATUS_REG, &status, 1);
    if (err != ESP_OK) return err;
    // Only TDA(bit2)/XLDA(bit0) are defined. Reject floating MISO=0xff too.
    if (status & ~0x05) return ESP_ERR_INVALID_RESPONSE;
    if (!(status & 1)) return ESP_ERR_NOT_FINISHED;
    err = read_bytes(device, OUTX_L_A, raw, sizeof(raw));
    if (err != ESP_OK) return err;
    float measured[3];
    for (unsigned axis = 0; axis < 3; ++axis) {
        int16_t value = (int16_t)((uint16_t)raw[2 * axis] | ((uint16_t)raw[2 * axis + 1] << 8));
        if (value == INT16_MIN || value == INT16_MAX) return ESP_ERR_INVALID_SIZE;
        measured[axis] = value * 0.000061f; // Datasheet sensitivity at +/-2g.
    }
    memcpy(xyz, measured, sizeof(measured));
    return ESP_OK;
}

esp_err_t iis3dwb_read(spi_device_handle_t device, float xyz[3])
{
    if (!device || !xyz) return ESP_ERR_INVALID_ARG;
    // Acquisition belongs to one device only for its status+XYZ pair. Never
    // hold pipe's reservation while using reference: that would block forever.
    esp_err_t err = spi_device_acquire_bus(device, portMAX_DELAY);
    if (err != ESP_OK) return err;
    err = read_xyz(device, xyz);
    spi_device_release_bus(device); // Also release on stale data/clip/SPI error.
    return err;
}
