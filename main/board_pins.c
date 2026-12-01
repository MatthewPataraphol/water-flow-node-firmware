#include "board_pins.h"
#include "driver/gpio.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32
#include "esp_efuse.h"
#include "soc/efuse_defs.h"
#endif

bool board_sensor_gpio_valid(int pin, bool output)
{
    if (!GPIO_IS_VALID_GPIO(pin) || (output && !GPIO_IS_VALID_OUTPUT_GPIO(pin))) {
        return false;
    }
    // UART0 console, and unavailable/reserved GPIO16/17 on this board.
    if (pin == 1 || pin == 3 || pin == 16 || pin == 17) {
        return false;
    }
    bool pico_v3_02 = false;
#if CONFIG_IDF_TARGET_ESP32
    // Read-only package identification; never writes eFuses.
    pico_v3_02 = esp_efuse_get_pkg_ver() == EFUSE_RD_CHIP_VER_PKG_ESP32PICOV302;
#endif
    if (pico_v3_02) {
        // PICO-V3-02 flash CLK/CS = 6/11; PSRAM CS/CLK = 9/10.
        // GPIO18/23 are internal/not exposed; Feather RX7/TX8 ARE available.
        return pin != 6 && pin != 9 && pin != 10 && pin != 11 &&
               pin != 18 && pin != 23;
    }
    return pin < 6 || pin > 11; // Conservative on other/unknown ESP32 packages.
}
