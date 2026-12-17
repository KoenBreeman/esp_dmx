/* Force-included: tiny compatibility shims for IDF macros missing from the
 * repository's own host mocks. */
#pragma once
#ifndef ESP_LOGD
#define ESP_LOGD(tag, ...) ((void)(tag))
#endif
#ifndef taskYIELD
#define taskYIELD() ((void)0)
#endif
