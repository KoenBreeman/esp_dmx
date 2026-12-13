#include "service.h"

bool dmx_driver_is_accessible(dmx_port_t port)
{
    return dmx_driver_is_installed(port);
}
