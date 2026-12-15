#pragma once
#include "../../driver_semaphore_test_mocks/freertos/semphr.h"
BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t, BaseType_t *);
