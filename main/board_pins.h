#pragma once

#include <stdbool.h>

// SDK direction mask plus package-specific console/memory restrictions.
bool board_sensor_gpio_valid(int pin, bool output);
