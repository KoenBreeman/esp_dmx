#pragma once

#define ESP_IDF_VERSION_VAL(major, minor, patch) \
    (((major) << 16) | ((minor) << 8) | (patch))

#ifndef ESP_IDF_VERSION_MAJOR
#define ESP_IDF_VERSION_MAJOR 5
#endif

#ifndef ESP_IDF_VERSION_MINOR
#if ESP_IDF_VERSION_MAJOR == 6
#define ESP_IDF_VERSION_MINOR 1
#else
#define ESP_IDF_VERSION_MINOR 4
#endif
#endif

#ifndef ESP_IDF_VERSION_PATCH
#if ESP_IDF_VERSION_MAJOR == 6
#define ESP_IDF_VERSION_PATCH 1
#else
#define ESP_IDF_VERSION_PATCH 3
#endif
#endif

#ifndef ESP_IDF_VERSION
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL( \
    ESP_IDF_VERSION_MAJOR, ESP_IDF_VERSION_MINOR, ESP_IDF_VERSION_PATCH)
#endif
