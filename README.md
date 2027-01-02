# ESP-DMX – ESPHome Fork

This repository is a fork of [ESP-DMX](https://github.com/someweisguy/esp_dmx), originally created by [@someweisguy](https://github.com/someweisguy).

Many thanks to someweisguy for the original work and contribution to the ESP community.

This fork provides continued development of ESP-DMX, with a particular focus on ESPHome integration, reliable DMX/RDM communication and support for additional ESP32 hardware platforms.

All credit for the original implementation goes to the original author.

# esp_dmx

ESP-DMX is a library for transmitting and receiving ANSI-ESTA E1.11 DMX-512A and ANSI-ESTA E1.20 Remote Device Management (RDM) using Espressif ESP32 microcontrollers.

The library provides synchronous and asynchronous DMX communication through hardware UART peripherals. It includes packet handling, timing control, error checking, DMX metadata extraction, RDM controller and responder functionality, device discovery and parameter management.

This fork extends the original implementation with the following features and improvements.

## Development roadmap (v5-next)

This branch contains development previews, not released versions. The planned
v5.0.0 release is maintained separately under feature freeze. See the
[release roadmap](ROADMAP.md) for scope, dependencies and validation gates.

| Planned release | Focus |
| --- | --- |
| v5.0.0 | Buffered RX, timing, reliability and lifecycle |
| v5.1.0 | RDM core, controller transactions and subdevices |
| v5.2.0 | Owner-backed RDM network configuration |
| v5.3.0 | Generic File Transfer codecs and transfer ownership |
| v5.4.0 | Inventory, endpoints and routing ownership |

Each release requires independent review and validation. Historical host and
firmware results below do not establish acceptance of the full v5-next branch.

## Key Features

### DMX communication
- DMX-512A transmission and reception.
- Configurable UART peripherals and communication pins.
- Variable-length DMX frame handling.
- Start-code detection and packet metadata.
- Synchronous and asynchronous read/write operations.
- Configurable DMX and RDM timing.
- Error detection and packet validation.

### Buffered, event-driven RX frame handling

- Three fixed 513-byte receive buffers per port, with separate DMX and RDM READY queues.
- Reserve storage on the actual first received start code, not at BREAK. Capture the initial data in the same receive operation.
- Protect READY and LEASED data from overwrite; release buffers after consumption.
- Publish complete non-RDM universes at 513 bytes; shorter DMX frames normally complete at the next BREAK.
- Independent DMX and RDM receive APIs and an ISR-safe DMX-ready notification callback.
- Optional DMX-only receive policy (`rx_dmx_only`) that ignores RDM traffic and makes all three buffers available to DMX.

The finite pool reduces avoidable frame loss but cannot guarantee lossless reception under arbitrary load. If no eligible buffer is available, the incoming frame is dropped; no legacy fallback delivers it. See [RX Buffer Pool Architecture](#rx-buffer-pool-architecture) and the [migration guide](MIGRATION.md).

### RDM functionality
- RDM controller and responder functionality.
- RDM packet parsing, validation and response handling.
- Device discovery and UID management.
- GET and SET parameter operations.
- Root-device and sub-device parameter management.
- Automatic sub-device creation when parameters are registered in contiguous address order.
- Validation of sub-device addresses and existence.
- Transactional `RDM_SUB_DEVICE_ALL` SET for participating sub-devices, excluding root. See the [transaction contract](docs/Fix22U-RDM-contract.md).
- RDM response processing with protected RX buffer access.

### UART and hardware support
- Hardware UART support for compatible ESP32 targets.
- Low-power UART (LP-UART) support for ESP32-C6 and ESP32-H2.
- ESP-IDF HAL-based UART register access.
- Platform-aware interrupt and peripheral handling.
- Compatibility work for ESP-IDF 5 and ESP-IDF 6.

### Reliability and concurrency
- ISR-safe RX buffer pool operations.
- Explicit buffer ownership and lease management.
- Protection against concurrent buffer modification.
- Safe buffer cleanup on error and early-return paths.
- Backward-compatible receive handling.

### ESPHome integration
This fork is maintained with ESPHome integration as a primary goal. It includes driver and RDM improvements required for reliable DMX and RDM operation within ESPHome applications.

The implementation aims to preserve the original ESP-DMX public API and existing functionality wherever possible while improving the internal receive architecture and expanding hardware support.

ESP-IDF applications can use the [optional v5.2-v5.4 provider contracts and standalone examples](docs/r186-89-integration.md)
without ESPHome. They are development features, disabled by default; the
application supplies networking, firmware trust and upstream transport policy.

## Testing and verification

**Historical v5.0.0 development baseline — not a release claim.** The following verification evidence describes the functional baseline [791f135f](https://github.com/KoenBreeman/esp_dmx/commit/791f135ff056286979f97c5ecdae488588de55e5). The version metadata still reports 4.1.0. See the [changelog](CHANGELOG.md) and [migration guide](MIGRATION.md) for changed receive semantics and remaining release work.

The current functional baseline passed all seven ESP-DMX CI workflows.
Host regressions exercise production receive, pool, RDM controller
and responder logic using deterministic hardware/RTOS boundaries.
See the current and historical verification sections for the scope
and limitations of this evidence.

Hardware validation of sustained DMX/RDM operation, physical timing,
cache-disabled execution and LP-UART remains separate from software
validation. Two historical short-frame expectations remain deferred.

For installation instructions, API usage, DMX/RDM protocol background and code examples, see the sections below.

## Library Installation

### Arduino

Use the matching Arduino-ESP32 framework and clone this fork into your Arduino `libraries` directory. Include `#include "esp_dmx.h"` in your sketch. The Arduino IDE Library Manager may provide a different upstream version; pin this fork when testing the new receive APIs. Follow Espressif's [Arduino-ESP32 installation instructions](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html). Arduino-ESP32 core package compatibility with the strict minimum ESP-IDF 5.4.3 is unverified: official 3.2.0 ships IDF 5.4.1 and 3.2.1 ships IDF 5.4.2 (both below 5.4.3). The first Arduino cores with IDF >= 5.4.3 are the 3.3.x line (IDF 5.5.x). For strict IDF 5.4.3 use ESP-IDF component mode. Arduino-ESP32 2.x is not supported.

### ESP-IDF

Clone this fork into your project's `components` directory and include `#include "esp_dmx.h"` in the application. Check out the exact revision you intend to use. Minimum supported ESP-IDF is 5.4.3. The planned validation matrix covers ESP-IDF 5.4.3, 5.5.1 and 6.1.1. ESP-IDF 4.x is not supported.

### PlatformIO

Pin this fork in your project's `lib_deps` or install it in the appropriate component directory rather than relying on an unrelated registry release. Include `#include "esp_dmx.h"` in the application. The matching framework and target must be tested separately.

This library includes a `Kconfig` file for configuring build options on ESP32. With ESP-IDF, using the project's `components` directory can allow configuration of the library's build options. See [Using Flash or Disabling Cache](#using-flash-or-disabling-cache).

## Quick-Start Guide

To get started, call the following code in your `setup()` function if using Arduino, or `app_main()` in your `main.c` file if using ESP-IDF.

```c
const dmx_port_t dmx_num = DMX_NUM_1;

// First, use the default DMX configuration...
dmx_config_t config = DMX_CONFIG_DEFAULT;

// ...declare the driver's DMX personalities...
const int personality_count = 1;
dmx_personality_t personalities[] = {
  {1, "Default Personality"}
};

// ...install the DMX driver...
dmx_driver_install(dmx_num, &config, personalities, personality_count);

// ...and then set the communication pins!
const int tx_pin = 17;
const int rx_pin = 16;
const int rts_pin = 21;
dmx_set_pin(dmx_num, tx_pin, rx_pin, rts_pin);
```

To write data to the DMX bus, two functions are provided. The function `dmx_write()` writes data to the DMX buffer and `dmx_send()` sends the data out onto the bus. The function `dmx_wait_sent()` is used to block the task until the DMX bus is idle.

```c
uint8_t data[DMX_PACKET_SIZE] = {0};

while (true) {
  // Write to the packet and send it.
  dmx_write(dmx_num, data, DMX_PACKET_SIZE);
  dmx_send(dmx_num);
  
  // Do work here...

  // Block until the packet is finished sending.
  dmx_wait_sent(dmx_num, DMX_TIMEOUT_TICK);
}
```

For new DMX receivers, use `dmx_receive_dmx()` to obtain a completed DMX frame, then read the driver-owned snapshot using `dmx_read()`. This path does not consume RDM frames. If the port will never use RDM, set `config.rx_dmx_only = true` before driver installation (see [Installing the Driver](#installing-the-driver)). Otherwise retain the default false and run a separate RDM request consumer if RDM responder operation is required.

```c
// Run in a single DMX consumer task, after successful driver installation.
uint8_t rx_data[DMX_PACKET_SIZE_MAX];
dmx_packet_t packet;
while (true) {
  size_t n = dmx_receive_dmx(dmx_num, &packet, sizeof(rx_data), DMX_TIMEOUT_TICK);
  if (n > 0 && packet.err == DMX_OK && packet.sc == 0) {
    if (dmx_read(dmx_num, rx_data, n) == n) {
      // Process the received slots 1 through n - 1.
    }
  }
  // Handle errors or application-level signal timeout as needed.
}
```

For an event-driven application, pass zero wait ticks and register a DMX-ready callback instead of polling. For RDM response processing, use `rdm_receive_request()` followed promptly by `rdm_send_response()` in the same task. Existing single-task mixed receivers can still use `dmx_receive()`; do not combine mixed and independent receive models on one port. See [Reading DMX](#reading-dmx), [RDM Responder](#rdm-responder) and the [migration guide](MIGRATION.md).

## What is DMX?

DMX is a unidirectional communication protocol used primarily in the entertainment industry to control lighting and stage equipment. DMX is transmitted as a continuous stream of packets using half-duplex RS-485 signalling with a standard UART port. DMX devices are typically connected using XLR5 in a daisy-chain configuration but other connectors such as XLR3 are common in consumer products.

Each DMX packet begins with a high-to-low transition called the break, followed by a low-to-high transition called the mark-after-break, followed by an eight-bit byte. This first byte is called the start code. The start-of-packet break, mark-after-break, and start code is called the reset sequence. After the reset sequence, a packet of up to 512 data bytes may be sent.

DMX imposes very strict timing requirements to allow for backwards compatibility with older lighting equipment. Frame rates may range from 1fps to up to approximately 830fps. A typical DMX controller transmits packets between approximately 25fps to 44fps. DMX receivers and transmitters have different timing requirements which must be adhered to carefully to ensure commands are processed.

Today, DMX often struggles to keep up with the demands of the latest hardware. Its low data rate and small packet size sees it losing market popularity over more capable protocols. However its simplicity and robustness often makes it the first choice for small scale projects.

For in-depth information on DMX, see the [ANSI E1.11-2024](https://tsp.esta.org/tsp/documents/published_docs.php).

### What is RDM?

RDM stands for Remote Device Management. It is an extension to the DMX protocol to allow intelligent, bidirectional communication between devices from multiple manufacturers utilizing a modified DMX data link. RDM permits a console or other controlling device to discover and then configure, monitor, and manage intermediate and end-devices connected through a DMX network.

When RDM capable devices must be configured but are inconveniently out of reach, it is said that RDM is "faster than the ladder." Instead of needing to climb a ladder to reach a device users are able to make changes to device settings from their DMX controller.

For in-depth information on RDM, see the [ANSI E1.20-2025](https://tsp.esta.org/tsp/documents/published_docs.php).

## DMX Basics

A typical DMX system uses one controller and a daisy-chained
RS-485 data link. Use suitable DMX cable and terminate the far
end of the link with a nominal 120-ohm termination resistor
across the differential data pair.

Correct termination is required for DMX, not only for RDM.
RDM additionally requires suitable bidirectional line
termination and biasing at the controller.

Respect the electrical loading limits of each segment.
The traditional RS-485 limit is 32 unit loads, not necessarily
32 physical fixtures. Use suitable active splitters or
repeaters when additional segments are required.

### Addresses and the Start Code

DMX addresses are needed for DMX controllers to communicate with fixtures. A fixture's address can be set between 1 and 512 (inclusive) by setting the fixture's DIP switches or by using the fixture's built-in display. DMX addresses correspond to DMX slots in a DMX packet. DMX address one is mapped to DMX packet slot one. Each DMX slot is an 8-bit number. A slot's minimum value is 0 and its maximum value is 255. To control a DMX dimmer set to DMX address five, DMX packet slot five must be written. To set the DMX dimmer to full intensity, slot five must be written to value 255. To set the dimmer to zero intensity, slot five must be written to value 0. Setting slot five to any value in between will dim the intensity appropriately.

Slot zero in the DMX packet is called the DMX start code. The start code informs DMX fixtures what type of packet is being sent. Standard DMX packets use a start code of `0x00`, also called the null start code. DMX fixtures will not respond to DMX packets unless the packet begins with a null start code! A list of the other supported start codes can be found in the [DMX start codes](#dmx-start-codes) section.

### Footprints

Many DMX fixtures support multiple controllable DMX parameters. Fixtures that support multiple parameters use multiple DMX addresses. An RGB LED fixture is a common example of a multi-parameter fixture. It uses three parameters: red, green, and blue. In this example, this fixture would therefore use three, consecutive DMX addresses. This is called the fixture's DMX footprint. The red, green, and blue parameters of an RGB LED fixture set to DMX address five can be controlled by writing to slots five, six, and seven, respectively. A fixture's DMX footprint can be found by reading its user manual. It is possible to address multiple DMX fixtures so that their DMX footprints overlap but this is uncommon.

Multi-parameter fixtures may support multiple footprints. On a fixture that supports multiple footprints, only one footprint can be active at a time. Larger footprints may be used to provide finer control of the fixture's DMX parameters. Conversely, smaller footprints may be used when finer control of a fixture is not needed. Instructions to change a fixture's active footprint may be found by consulting its user manual.

A fixture which supports multiple footprints is said to possess multiple personalities. Each DMX personality may support a different footprint.

### Universes

When more than 512 DMX addresses are used, it is required to use multiple DMX ports. Each DMX port is called a DMX universe. DMX fixtures can be uniquely identified by their DMX universe and address numbers. A common way to notate this is by separating the universe and address with a `/`. Therefore `3/475` represents universe three, address 475. It is important to understand that DMX fixtures are not aware of the concept of a universe. A fixture set to DMX address one will respond to writes to slot one on whichever universe to which it is connected.

## RDM Basics

Compared to DMX, RDM is a fairly complex protocol which utilizes different packet and data types depending on the information that is being requested. This library attempts to abstract away many of the details of the RDM implementation to facilitate code ease-of-use while still providing a powerful feature set. The following sections are intended to provide an introduction to RDM as it pertains to this library. For a more comprehensive introduction of RDM, see the [ANSI E1.20-2025](https://tsp.esta.org/tsp/documents/published_docs.php).

### Unique IDs

In an RDM network, there is one controller device and several responder devices. Each device in the network has a Unique ID (UID) which uniquely identifies itself against others in the network. If an RDM device has multiple DMX ports, it may possess multiple UIDs; one for each DMX port. UIDs are 48-bits long. The most-significant 16-bits are a device's manufacturer ID. Devices made by the same manufacturer have the same most-significant 16-bits. The remaining, 32 least-significant-bits are a device's device ID. Readers may draw a reasonable comparison to MAC addresses in IP networking equipment. Every IP capable device has at least one MAC address and if they have multiple network interfaces they may have multiple MAC addresses. Similarly, the most significant bits in a MAC address identify a network interface's manufacturer.

UIDs are represented in text by displaying the UID in hexadecimal and by separating the manufacturer ID from the device ID with a `:`. If a device has a manufacturer ID with a value of `0xabcd` and device ID with a value of `0x12345678`, its full UID would be displayed as `abcd:12345678`.

When a controller device composes an RDM request, it must be addressed using a destination UID. The recipient of a request may be a single device, by using the device's UID, or multiple devices, by using a broadcast UID. Broadcast UIDs can be addressed to every device of a specific manufacturer or to all devices on the RDM network. To send a manufacturer broadcast, the destination UID's manufacturer ID must match the manufacturer ID of the desired manufacturer, and the device ID must be `ffffffff`. To broadcast to every device with the manufacturer ID of `05e0`, the UID must be set to `05e0:ffffffff`. The UID used to broadcast to all devices on the RDM network is `ffff:ffffffff`.

The lowest possible UID is `0001:00000000` and the highest possible UID is `ffff:fffffffe`. In practice the manufacturer ID `ffff` is not permitted so real-world RDM devices would never possess a UID higher than `7fff:fffffffe`. This library represents the maximum UID with the constant `RDM_UID_MAX`.

Organizations may apply for a unique manufacturer ID by contacting ESTA. The instructions to do so and a list of registered manufacturer IDs can be found [here](https://tsp.esta.org/tsp/working_groups/CP/mfctrIDs.php). This software library is registered and listed with the manufacturer ID of `05e0`. Users of this library may use this manufacturer ID for their devices.

In this library, UIDs are represented with the `rdm_uid_t` type. The macro `rdm_uid_broadcast_man()` can be used to create a UID which broadcasts to the desired manufacturer ID and the constant `RDM_UID_BROADCAST_ALL` can be used to broadcast to all devices on the RDM network.

### Sub-devices

RDM sub-devices allow a single physical RDM device to expose multiple independently addressable logical devices. Each sub-device can have its own set of supported parameters and parameter values.

The root device is addressed using sub-device number `0x0000` (`RDM_SUB_DEVICE_ROOT`). The special address `0xffff` (`RDM_SUB_DEVICE_ALL`) refers to all sub-devices where supported by the operation.

This fork extends the original sub-device handling with the following functionality:

- **Automatic sub-device creation:** Register in contiguous order starting at 1; remove in reverse order.
- **Independent parameter registration:** Parameters can be registered separately for the root device and individual sub-devices.
- **Sub-device validation:** Requests are checked against the registered sub-devices, preventing access to non-existent or unsupported sub-devices.
- **Root and sub-device separation:** The root device and its sub-devices can expose different parameters and parameter values.
- **SET operations for all sub-devices:** Supported SET operations can target `RDM_SUB_DEVICE_ALL`, allowing the operation to be applied across registered sub-devices.

GET requests must target the root device or an individual sub-device. `RDM_SUB_DEVICE_ALL` is not a valid target for GET requests.

The automatic sub-device management simplifies application development: applications can register parameters for a sub-device without having to manage the sub-device creation and parameter-dispatch mechanism themselves.

### Parameters

RDM requests must be able to fetch and update parameters. The RDM standard specifies more than 50 different Parameter IDs (PIDs) which a device may support. The standard also specifies that manufacturers may define custom PIDs for their devices.

Most PIDs can be either GET or SET if the responding device supports the requested PID. Some PIDs may support GET but do not support SET, and vice versa. Some PIDs may support both GET and SET. Three PIDs cannot be GET nor SET. These three PIDs are used for the RDM discovery algorithm. They are `DISC_UNIQUE_BRANCH`, `DISC_MUTE`, and `DISC_UN_MUTE`. This library provides constants for each PID. Each PID in this library is prefixed with `RDM_PID_`. Therefore, `DISC_UNIQUE_BRANCH` would become `RDM_PID_DISC_UNIQUE_BRANCH`. This document will refer to PIDs by their prefixed names for consistency of documentation.

RDM specifies that every device (but not its sub-devices necessarily) must support a specific set of PIDs to ensure proper communication between devices. The list of the supported and the required PIDs can be found in the [appendix](#parameter-ids).

GET requests may not be sent to all sub-devices of a root device. It is therefore not permitted to send a GET request to `RDM_SUB_DEVICE_ALL`.

### Discovery

When making RDM requests it is typically needed (but not required) to discover the UIDs of the devices on the RDM network. The discovery process begins with the controller device broadcasting an `RDM_PID_DISC_UNIQUE_BRANCH` command to all devices. The data included in this request consist of an address space defined by a UID lower bound and UID upper bound. Responding devices respond to `RDM_PID_DISC_UNIQUE_BRANCH` requests if their UID is greater-than-or-equal to the lower bound and less-than-or-equal to the upper bound. When multiple devices respond at the same time, data collisions can occur. When a data collision occurs, the controller divides the address space in two. An `RDM_PID_DISC_UNIQUE_BRANCH` request is sent to each new address space. This is repeated until a single device is found within an address space.

When a single device is found within an address space, that device is sent an `RDM_PID_DISC_MUTE` request to mute its response to future `RDM_PID_DISC_UNIQUE_BRANCH` requests. When responding to `RDM_PID_DISC_MUTE` requests, devices that have multiple RDM ports return a binding UID which represents its primary UID.

Some RDM devices act as proxy devices. A proxy device is any inline device that acts as an agent or representative for one or more devices. A proxy device shall respond to all controller messages on behalf of the devices it represents as if it is the represented device. If a device is acting as a proxy device or if it is proxied by another device, it will indicate so in its response to `RDM_PID_DISC_MUTE` and `RDM_PID_DISC_UN_MUTE` requests.

Discovery should be performed periodically as discovered devices may be removed from the RDM network or new devices may be added. Before restarting the discovery algorithm, a `RDM_PID_DISC_UN_MUTE` request should be broadcast to all devices in order to detect if devices were removed from the RDM network.

### Responses

Addressed non-broadcast requests normally require a response. UID broadcasts do not receive ordinary responses; the conditional discovery response to DISC_UNIQUE_BRANCH is the exception. Response types include:

- `RDM_RESPONSE_TYPE_ACK` indicates that the responder has correctly received the controller message and is acting upon the request.
- `RDM_RESPONSE_TYPE_ACK_OVERFLOW` indicates that the responder has correctly received the controller message and is acting upon the request, but there is more response data available than will fit in a single response packet. To receive the remaining information, controllers are able to send repeated requests to the same PID until the remaining information can fit in a single message.
- `RDM_RESPONSE_TYPE_ACK_TIMER` indicates that the responder is unable to supply the requested GET information or SET confirmation within the required response time. When sending this response, responding devices include an estimated response time that must elapse before the responder can provide the required information.
- `RDM_RESPONSE_TYPE_NACK_REASON` indicates that the responder is unable to reply with the requested GET information or unable to process the specified SET command. Responding devices must include a NACK reason code in their response. NACK reason codes are enumerated in the [appendix](#nack-reason-codes).

Two additional response types are defined for this library. These response types are included to assist users with processing RDM data.

- `RDM_RESPONSE_TYPE_NONE` indicates that no response was received.
- `RDM_RESPONSE_TYPE_INVALID` indicates that a response was received, but the response was invalid. This can occur for several reasons including an invalid checksum, or an invalid packet format.

Responders must respond to every non-broadcast RDM request as well as every broadcast `RDM_PID_DISC_UNIQUE_BRANCH` request if their RDM discovery is un-muted and if their UID falls within the request's address space. When responding to `RDM_PID_DISC_UNIQUE_BRANCH` requests, responders shall not send a DMX break and mark-after-break in order to improve discovery times and shall encode their response to reduce data loss during data collisions. The omission of the DMX break and mark-after-break is handled automatically by the DMX driver. Responders may only respond to `RDM_PID_DISC_UNIQUE_BRANCH`, `RDM_PID_DISC_MUTE`, and `RDM_PID_DISC_UN_MUTE` requests with `RDM_RESPONSE_TYPE_ACK`.

## Configuring the DMX Port

The DMX driver’s functions identify each of the UART controllers using `dmx_port_t`. This identification is needed for all the following function calls.

### Installing the Driver

Before any DMX functions may be called, the DMX driver must be installed. Install the driver by calling `dmx_driver_install()`. This function will allocate the necessary resources for the DMX driver. It instantiates the driver to default DMX timing. The following parameters are passed to this function:

- The DMX port to use.
- The DMX configuration to use. The macro `DMX_CONFIG_DEFAULT` can be used to declare a struct with the default configuration.
- The DMX personalities that the device will use. This is an array of `dmx_personality_t`. If the device does not use any DMX slots this value can be `NULL`.
- The personality count or 0 if the device does not use any DMX slots. The maximum number of personalities allowed is 255.

```c
dmx_config_t config = DMX_CONFIG_DEFAULT;
dmx_personality_t personalities[] = {
  {1, "Single-channel Mode"},  // Single-address DMX personality
  {3, "RGB"},                  // Three-address RGB mode
  {4, "RGBW"},                 // Four-address RGBW personality
  {7, "RGBW with Macros"}      // RGBW with three additional macro parameters
};
const int personality_count = 4;
dmx_driver_install(DMX_NUM_1, &config, personalities, personality_count);
```

The `dmx_config_t` sets permanent configuration values within the DMX driver. These values are used to configure the DMX device and for the RDM responder. The fields in the `dmx_config_t` include:

- `interrupt_flags` The interrupt allocation flags to use. The default value is `DMX_INTR_FLAGS_DEFAULT`.
- `root_device_parameter_count` The number of parameters that the root device supports. This is the number of parameters that may be registered on the root device. The default value is `32`.
- `sub_device_parameter_count` The number of parameters that the sub-devices support. This is the number of parameters that may be registered per sub-device. The default value is `0`.
- `model_id` This field identifies the device model ID of the root device. This is an arbitrary value set by the user to uniquely identify different models of RDM devices made by a single manufacturer from one another. The default value is `0`.
- `product_category` Devices shall report a product category based on the product's primary function. The product categories are enumerated in `product_category_t`. The default value is `RDM_PRODUCT_CATEGORY_FIXTURE`.
- `software_version_id` This field indicates the software version ID for the device. The software version ID is a 32-bit value determined by the manufacturer. The default value is based on the current version of *esp_dmx*.
- `software_version_label` This RDM parameter is used to get a descriptive ASCII text label for the device's operating software version. The descriptive text returned by this parameter is intended for display to the user. The default value is a string based on the current version of *esp_dmx*.
- `queue_size_max` The maximum size of the RDM queue. Setting this value to 0 disables the RDM queue. The default value is `32`.
- `rx_dmx_only` Ignore RDM start codes on RX and make all three pool buffers available to DMX. Default `false`. Set before installation; reinstall to change. Do not use RDM controller or responder operations on a DMX-only port.

The `dmx_personality_t` type is a struct which contains two fields: `footprint` and `description`. The `footprint` field is the DMX footprint of the personality. This is the number of DMX slots which this footprint uses. The `description` field is a string which describes the purpose of the DMX personality. This field is used for RDM responses and may be up to 33 characters long including a null-terminator.

```c
dmx_config_t config = {
  .interrupt_flags = DMX_INTR_FLAGS_DEFAULT,
  .root_device_parameter_count = 32,
  .sub_device_parameter_count = 0,
  .model_id = 0,
  .product_category = RDM_PRODUCT_CATEGORY_FIXTURE,
  .software_version_id = ESP_DMX_VERSION_ID,
  .software_version_label = ESP_DMX_VERSION_LABEL,
  .queue_size_max = 32,
  .rx_dmx_only = false
};
dmx_driver_install(DMX_NUM_1, &config, personalities, personality_count);
```

### Setting Communication Pins

After the DMX driver is installed, users can configure the physical GPIO pins to which the DMX port will be connected. To do this, call the function `dmx_set_pin()` and specify which GPIO should be connected to the TX, RX, and RTS signals. If you want to keep a currently allocated pin to a specific signal, pass the macro `DMX_PIN_NO_CHANGE`. This macro should also be used if a pin isn't used.

```c
// Set TX: GPIO16 (port 2 default), RX: GPIO17 (port 2 default), RTS: GPIO21.
dmx_set_pin(DMX_NUM_1, DMX_PIN_NO_CHANGE, DMX_PIN_NO_CHANGE, 21);
```

### Timing Configuration

In most situations it is not necessary to adjust the default timing of the DMX driver. Nevertheless, this library allows for individual configuration of the DMX baud rate, break, and mark-after-break for the DMX controller. These functions have no effect when receiving DMX; they only effect the baud rate, break, and mark-after-break when sending DMX or RDM. After the DMX driver has been installed, the following functions may be called.

```c
dmx_set_baud_rate(DMX_NUM_1, DMX_BAUD_RATE);     // Set DMX baud rate.
dmx_set_break_len(DMX_NUM_1, DMX_BREAK_LEN_US);  // Set DMX break length.
dmx_set_mab_len(DMX_NUM_1, DMX_MAB_LEN_US);      // Set DMX MAB length.
```

If timing values that are not within the DMX specification are passed to these functions, the values will be clamped so that they are within DMX specification. Note that it is possible to set driver timing to be within DMX specification but not within RDM specification. Care must be used when using these functions to ensure that RDM capabilities are maintained.

The above functions each have `_get_` counterparts to retrieve the currently set DMX timing parameters.

## Reading and Writing DMX

DMX is a unidirectional protocol. This means that on the DMX bus only one device can transmit commands and many devices listen for commands. Therefore, this library permits either reading or writing to the bus but not both at once. If sending and receiving data concurrently is desired, users can use two UART ports and install a driver on each port.

### Reading DMX

Choose one receive model per port. New applications should use `dmx_receive_dmx()` for DMX and, when acting as an RDM responder, `rdm_receive_request()` followed by `rdm_send_response()` in a separate consumer task. Existing single-task receivers may use the mixed `dmx_receive()` or `dmx_receive_num()` API. Do not combine mixed reception with independent reception on the same port.

| API | Behaviour |
| --- | --- |
| `dmx_receive_dmx(port, &packet, size, wait_ticks)` | Consume the next queued DMX frame; never consume the RDM queue. |
| `dmx_receive(port, &packet, wait_ticks)` | Mixed reception; eligible RDM frames take priority over queued DMX. Requests the full maximum copy length. |
| `dmx_receive_num(port, &packet, size, wait_ticks)` | Mixed reception with a maximum snapshot copy length, not an early-completion threshold. |
| `rdm_receive_request(port, wait_ticks)` | Receive a valid RDM request candidate, retaining a private pending request for same-task dispatch. Does not change the DMX snapshot. |
| `dmx_set_rx_ready_callback(port, callback, context)` | Register an ISR notification after successful DMX publication. Not a data-access API. |

Receive calls check queued frames before waiting. `wait_ticks` is in FreeRTOS ticks; zero is non-blocking, and `DMX_TIMEOUT_TICK` is a conventional DMX wait interval. A zero return can mean no queued frame, timeout or inability to receive; it does not alone establish cable disconnection. Controller transactions use their own response handling and timing.

`size` is a maximum number of bytes to copy, including the start code. Use `DMX_PACKET_SIZE_MAX` (513) to avoid truncation. Do not pass zero as a copy limit. A shorter copy consumes the frame; a subsequent receive retrieves the next frame, not the remaining bytes. Mixed RDM reception retains the full pending request for dispatch even when the read snapshot is limited.

The optional `dmx_packet_t` reports:

- `err`: reception error or `DMX_OK`; always check before treating data as valid.
- `sc`: the received start code (slot zero).
- `size`: copied snapshot length, including the start code, at most 513 bytes.
- `is_rdm`: RDM traffic classification, not a guarantee of valid checksum or request eligibility.

```c
uint8_t data[DMX_PACKET_SIZE_MAX];
dmx_packet_t packet;
size_t n = dmx_receive_dmx(DMX_NUM_1, &packet, sizeof(data), DMX_TIMEOUT_TICK);
if (n > 0 && packet.err == DMX_OK && packet.sc == 0) {
  size_t copied = dmx_read(DMX_NUM_1, data, n);
  // Process only the bytes actually copied.
  (void)copied;
}
```

#### Frame completion

A complete, BREAK-armed, error-free non-RDM universe (start code plus 512 data slots) can become READY in the receive ISR at 513 bytes. Short DMX frames normally become READY at the next BREAK; previously learned frame length is not a completion threshold. The final short frame on an idle bus may therefore remain pending. A shorter legal DMX frame is not an error merely because the requested copy limit was larger.

Overlength detected before publication is rejected. Excess bytes discovered in a later interrupt after full-frame publication are discarded and recorded internally; published data cannot be revoked and no duplicate frame is published. RDM has its own format, validation and completion rules. ISR observation time is not a precise wire-level timestamp.

#### Reading the snapshot

`dmx_read()`, `dmx_read_offset()` and `dmx_read_slot()` read the driver-owned snapshot from the previous successful snapshot update, not live UART data or an application-owned pool lease. Read only the received length; the next receive that updates this snapshot replaces it. Use one snapshot consumer per port.

```c
uint8_t footprint[12];
// After receiving a valid null-start-code frame, read slots 5 through 16.
size_t copied = dmx_read_offset(DMX_NUM_1, 5, footprint, sizeof(footprint));
if (copied == sizeof(footprint)) {
  // The entire footprint was present in the snapshot.
}
int start_code = dmx_read_slot(DMX_NUM_1, 0);  // -1 when unavailable.
```

#### Event-driven reception

Register `dmx_set_rx_ready_callback()` from task context; registration may return false while the UART ISR is active. Retry safely while the driver remains valid. The callback runs outside the port spinlock but still in ISR context. It may only notify an application task or ISR-safe scheduler, must not call driver APIs or block, and must preserve a true `task_awoken` flag. For IRAM interrupts, the entire callback call path and accessed data must be cache-safe.

After registration, check the existing queue. On a wake, drain using `dmx_receive_dmx(..., 0)` until empty, or apply a bounded drain and explicitly arrange another wake if the budget is reached. Notifications are wake hints and can coalesce. Unregister successfully before releasing callback context or destroying its task. See the [migration guide](MIGRATION.md#4-event-driven-reception-without-a-polling-loop) for an example and shutdown rules.

### DMX Sniffer

This library offers an option to measure DMX break and mark-after-break timings of received data packets. The sniffer is much more resource intensive than the default DMX driver, so it must be explicitly enabled by calling `dmx_sniffer_enable()`.

The DMX sniffer installs an edge-triggered interrupt on the specified GPIO pin. This library uses the ESP-IDF provided GPIO ISR which allows the use of individual interrupt handlers for specific GPIO interrupts. The interrupt handler works by iterating through each GPIO to determine if it triggered an interrupt and if so, it calls the appropriate handler.

A quirk of the default ESP-IDF GPIO ISR is that lower GPIO numbers are processed earlier than higher GPIO numbers. It is recommended that the DMX read pin be shorted to a lower GPIO number in order to ensure that the DMX sniffer can run with low latency.

It is important to note that the sniffer requires a fast clock speed in order to maintain low latency. In order to guarantee accuracy of the sniffer, the ESP32 must be set to a CPU clock speed of at least 160MHz. This setting can be configured in `Kconfig` if the ESP-IDF is used.

Before enabling the sniffer tool, `gpio_install_isr_service()` must be called with the required DMX sniffer interrupt flags. The macro `DMX_SNIFFER_INTR_FLAGS_DEFAULT` can be used to provide the proper interrupt flags.

```c
gpio_install_isr_service(DMX_SNIFFER_INTR_FLAGS_DEFAULT);

const int sniffer_pin = 4; // Lowest exposed pin on the Feather breakout board.
dmx_sniffer_enable(DMX_NUM_1, sniffer_pin);
```

Break and mark-after-break timings are reported to the DMX sniffer when it is enabled. To read data from the DMX sniffer call `dmx_sniffer_get_data()` after a DMX packet is received to copy data into a `dmx_metadata_t` struct. If data is copied, the function will return `true`.

```c
dmx_packet_t packet;
if (dmx_receive(DMX_NUM_1, &packet, DMX_TIMEOUT_TICK)) {
  dmx_metadata_t metadata;
  if (dmx_sniffer_get_data(DMX_NUM_1, &metadata, DMX_TIMEOUT_TICK)) {
    printf("The DMX break length was: %i\n", metadata.break_len);
    printf("The DMX mark-after-break length was: %i\n", metadata.mab_len);
  }
}
```

### Writing DMX

To write to the DMX bus, `dmx_write()` can be called. This writes data to the DMX driver but it does not transmit a packet onto the bus. In order to transmit the data that was written, `dmx_send()` must be called.

```c
uint8_t data[DMX_PACKET_SIZE] = { 0, 1, 2, 3 };

// Write the packet and send it out on the DMX bus.
const int num_bytes_to_write = DMX_PACKET_SIZE;
dmx_write(DMX_NUM_1, data, num_bytes_to_write);
dmx_send(DMX_NUM_1);
```

It takes a typical DMX packet approximately 22 milliseconds to send. During this time, it is possible to write new data to the DMX driver with `dmx_write()` if non-RDM data is being sent. To do so would result in an asynchronous write which may not be desired. To write data synchronously it is required to wait until the DMX packet is finished being sent. The function `dmx_wait_sent()` is used for this purpose.

```c
uint8_t data[DMX_PACKET_SIZE] = { 0, 1, 2, 3 };

while (true) {
  // Send the DMX packet.
  dmx_send(DMX_NUM_1);

  // Process the next DMX packet (while the previous is being sent) here.
  for (int i = 1; i < DMX_PACKET_SIZE; i++) {
    data[i]++;  // Increment the value of each slot, excluding the start code.
  }

  // Wait until the packet is finished being sent before proceeding.
  dmx_wait_sent(DMX_NUM_1, DMX_TIMEOUT_TICK);

  // Now write the packet synchronously!
  dmx_write(DMX_NUM_1, data, DMX_PACKET_SIZE);
}
```

When sending DMX, the `dmx_send()` function sends the maximum number of slots allowed by the DMX standard. When an RDM packet is sent using `dmx_send()`, the DMX driver will automatically send only the slots which make up the RDM packet.

To send a specific number of DMX slots, the function `dmx_send_num()` may be used. The number of slots to send is ignored when sending RDM data.

```c
const int num_bytes_to_send = 96;
dmx_send_num(DMX_NUM_1, num_bytes_to_send);
```

An offset of DMX slots can be written using `dmx_write_offset()` and individual DMX slots can be written using `dmx_write_slot()`. This behavior is similar to reading an offset of DMX slots or reading a single DMX slot using `dmx_read_offset()` and `dmx_read_slot()`, respectively.

```c
uint8_t data[DMX_PACKET_SIZE] = { 0, 1, 2, 3 };

// Write slots 10 through 17 (inclusive)
const int offset = 10;
const size_t size = 7;
dmx_write_offset(DMX_NUM_1, offset, data, size);

// Set slot number 5 to value 127.
const int slot_num = 5;
const uint8_t value = 127;
dmx_write_slot(DMX_NUM_1, slot_num, value);

// Don't forget to call dmx_send()!
```

### DMX Parameters

Upon installing the DMX driver, some parameter values are set which may be get or set by the user. These parameters include the current DMX personality, the personality count, the footprint of a specified personality, the description of a personality, and the DMX start address.

Getting or setting the DMX start address can be done using `dmx_get_start_address()` and `dmx_set_start_address()`. When RDM is enabled, these functions behave similarly to `rdm_get_dmx_start_address()` and `rdm_set_dmx_start_address()`.

```c
// Get the DMX start address and increment it by one
uint16_t dmx_start_address = dmx_get_start_address(DMX_NUM_1);
dmx_start_address++;
if (dmx_start_address >= DMX_PACKET_SIZE_MAX) {
  dmx_start_address = 1;  // Ensure DMX start address is within bounds
}
dmx_set_start_address(DMX_NUM_1, dmx_start_address);
```

Personalities, the personality count, personality descriptions, and footprint sizes may be accessed with `dmx_get_current_personality()`, `dmx_set_current_personality()`, `dmx_get_personality_count()`, `dmx_get_personality_description()`, and `dmx_get_footprint()`. Personalities are indexed starting at one. There is no personality zero.

```c
const uint8_t personality_count = dmx_get_personality_count(DMX_NUM_1);
uint8_t current_personality = dmx_get_current_personality(DMX_NUM_1);
if (current_personality < personality_count) {
  // Increment the personality.
  current_personality++;
  /* It is ok if current_personality == personality_count because personalities
    start at 1, not 0! */

  // Get and print the new personality description and footprint.
  const char *desc = dmx_get_personality_description(DMX_NUM_1, 
                                                     current_personality);
  uint16_t footprint = dmx_get_footprint(DMX_NUM_1, current_personality);
  printf("Setting the current personality to %i: '%s'\n", current_personality,
         desc);
  printf("Personality %i has a footprint of %i\n", current_personality,
         footprint);
  
  dmx_set_current_personality(DMX_NUM_1, current_personality);
}
```

## Reading and Writing RDM

The library supports RDM controller and responder operation over the half-duplex DMX bus. Keep the default `rx_dmx_only = false` for RDM. Use the high-level functions in `rdm/controller.h` for controller transactions and `rdm/responder.h` for responder dispatch. These functions coordinate bus ownership, request identity, response validation and turnaround. Do not implement controller response reception by waiting on the independent DMX consumer or by mixing consumer APIs on one port.

Standard RDM messages contain at most 231 bytes of parameter data (257 bytes total including checksum). Discovery responses have a different format and are sent without BREAK or mark-after-break. The controller checks response identity, type, checksum and, for discovery, the requested UID range. Recognizable malformed DUB data during an expected discovery response may be reported as invalid activity rather than silence. This is not a guarantee of detecting every electrical collision or malformed response.

The responder validates request identity and response timing before transmission. Completion observations are tied to the RDM request, not continuously refreshed by following DMX slots. Application handlers must still run promptly; do not infer precise wire timing from task or ISR timestamps. See [RDM Responder](#rdm-responder).

### RDM Requests

This library supports the required PIDs specified in the RDM standard. Request functions in this library are named using the prefix `rdm_send_`, whether the request is a GET or a SET, and the parameter name. To GET the `RDM_PID_DEVICE_INFO` of a responder device, users can call `rdm_send_get_device_info()`. To SET a device's `RDM_PID_DMX_START_ADDRESS`, users can call `rdm_send_set_dmx_start_address()`. All GET request functions return `true` if an `RDM_RESPONSE_TYPE_ACK` was received or `false` if an `RDM_RESPONSE_TYPE_ACK` was not received. All SET request functions return the number of bytes received in the RDM parameter data if an `RDM_RESPONSE_TYPE_ACK` was received or 0 otherwise. For example `rdm_send_get_software_version_label()` will return the number of characters in the software version label that was received in the RDM response packet.

In addition to the DMX port number most RDM request functions use at least two arguments to determine where the RDM request should be directed. These arguments are `dest_uid`, the destination UID and `sub_device` the RDM sub-device which should receive the request.

When printing UIDs to the terminal, the macros `UIDSTR` and `UID2STR()` can be used in printf-like functions.

```c
rdm_uid_t dest_uid = {0x05e0, 0x44c06fbf};  // The destination UID
rdm_sub_device_t sub_device = RDM_SUB_DEVICE_ROOT;
rdm_ack_t ack;  // Stores response information

rdm_device_info_t device_info;  // Stores the response parameter data.
if (rdm_send_get_device_info(DMX_NUM_1, &dest_uid, sub_device, &device_info,
                             &ack)) {
  printf("Successfully received device info from " UIDSTR "!\n",
          UID2STR(ack.src_uid));
}

const uint16_t new_address = 123;  // The new RDM_PID_DMX_START_ADDRESS to send.
if (rdm_send_set_dmx_start_address(DMX_NUM_1, &dest_uid, sub_device, 
                                   new_address, &ack)) {
  printf("Device " UIDSTR " has been set to DMX address %i.\n",
          UID2STR(dest_uid), new_address);
}
```

Response information from requests is read into a `rdm_ack_t` pointer which is provided by the user. Users can use this type to ensure that requests were successful and, if they are not successful, handle errors. The `rdm_ack_t` type contains the following fields:

- `err` is set to a non-zero error value if an error occurred reading DMX data. This field only indicates if an error occurred reading raw DMX data. It does not indicate if an invalid RDM packet was received. More information on error handling can be found in the [Error Handling](#error-handling) section.
- `size` is the size of the received packet, including start code, RDM sub-start code, and checksum.
- `src_uid` is the UID of the device originating the response packet.
- `pid` is the PID of the response packet. This is typically the same as the PID which was sent in the request, but may differ for some requests.
- `type` is the type of the RDM response received. It can be any of the RDM response types enumerated in [Response Types](#response-types).
- `message_count` is used by an RDM responder to indicate that additional data is now available for collection by a controller.

The remaining field is a union which should be read depending on the value in `type`.

- `pdl` should be read if `type` evaluates to `RDM_RESPONSE_TYPE_ACK`. It describes the size of the RDM parameter data that was received.
- `timer` should be read if `type` evaluates to `RDM_RESPONSE_TYPE_TIMER`. It describes the number of FreeRTOS ticks that must elapse before the RDM responder will be ready to process the request.
- `nack_reason` should be read if `type` evaluates to `RDM_RESPONSE_TYPE_NACK_REASON`. It describes the NACK reason code that was received from the RDM responder.

### Discovering Devices

This library provides two functions for performing full RDM discovery. The function `rdm_discover_devices_simple()` is provided as a simple implementation of the discovery algorithm which takes a pointer to an array of UIDs to store discovered UIDs and returns the number of UIDs found.

```c
const int array_size = 10;
rdm_uid_t uids[array_size];

// This function blocks and may take some time to complete!
int num_uids = rdm_discover_devices_simple(DMX_NUM_1, uids, array_size);

printf("Discovery found %i UIDs!\n", num_uids);
```

Discovery can take several seconds to complete. Users may want to perform an action, such as update a progress bar, whenever a new UID is found. When this is desired, the function `rdm_discover_with_callback()` may be used to specify a callback function which is called when a new UID is discovered.

`RDM_PID_DISC_UNIQUE_BRANCH` requests support neither GET nor SET. This PID request can be accessed with the function `rdm_send_disc_unique_branch()`. `RDM_PID_DISC_UNIQUE_BRANCH` requests may only be sent to the root device, and may only be addressed to all devices on the RDM network. Therefore, the `dest_uid` and `sub_device` arguments are not provided for this function.

```c
rdm_ack_t ack;

// Define the address space within which devices will be discovered.
const rdm_disc_unique_branch_t branch = {
  .upper_bound = RDM_UID_MAX,
  .lower_bound = 0  // Set to 0000:00000000
};

rdm_send_disc_unique_branch(DMX_NUM_1, &branch, &ack);
if (ack.size > 0) {
  // Got a response!
  if (ack.type == RDM_RESPONSE_TYPE_ACK) {
    // Only one device was found - print its UID.
    printf("Found the UID " UIDSTR ".\n", UID2STR(ack.src_uid));
  } else if (ack.type == RDM_RESPONSE_TYPE_INVALID) {
    // The checksum was invalid indicating a data collision occurred.
    printf("Multiple devices detected within this address space!\n");

    // Branch the address space here...

  }
} else {
  // No response was received - stop searching this address space.
  printf("No RDM devices were discovered in this address space.\n");
}
```

`RDM_PID_DISC_MUTE` and `RDM_PID_DISC_UN_MUTE` similarly do not support GET nor SET. Devices may be muted and un-muted by using the functions `rdm_send_disc_mute()` and `rdm_send_disc_un_mute()`. These requests may be sent to any destination UID but may only be sent to the root device. The `dest_uid` argument is provided, but `sub_device` is not. `RDM_PID_DISC_MUTE` and `RDM_PID_DISC_UN_MUTE` requests receive the same response data from responders. Therefore `rdm_disc_mute_t` can be used to store parameter data from responder devices for both requests.

```c
rdm_uid_t dest_uid = RDM_UID_BROADCAST_ALL;
rdm_ack_t ack;

rdm_disc_mute_t mute;  // Stores the response parameter data.

rdm_send_disc_un_mute(DMX_NUM_1, &dest_uid, &mute, &ack);
if (ack.size > 0) {
  /* This code will never run because the RDM controller does not receive a
    response from RDM responders when the destination UID is a broadcast UID.
    Therefore its return value can be ignored and the function can be passed
    NULL instead of an rdm_ack_t pointer or an rdm_disc_mute_t pointer. */
}
```

### RDM Responder

An RDM responder must process relevant addressed requests promptly. With independent reception, run the following in one RDM task after configuring the driver and registering parameters:

```c
#include "rdm/responder.h"

// Run after installation with rx_dmx_only == false.
while (true) {
  if (rdm_receive_request(DMX_NUM_1, DMX_TIMEOUT_TICK)) {
    (void)rdm_send_response(DMX_NUM_1);
  }
}
```

The request is copied to driver-owned pending storage and its pool slot is released before dispatch. The same task must call `rdm_send_response()` before receiving again; a new receive abandons an unprocessed pending request. It can coexist with one independent `dmx_receive_dmx()` consumer without replacing that consumer's snapshot. Alternatively, keep the legacy single-task pattern of `dmx_receive()` followed by `rdm_send_response()` for a received RDM request; do not mix the two receive models.

`rdm_send_response()` returns true if a response was sent, not if every handler operation succeeded. A false return does not imply that no state change occurred. Eligible all-device or manufacturer UID broadcasts of SET, DISC_MUTE and DISC_UN_MUTE may be processed after a subsequent BREAK without sending a response. The driver claims their sequence before dispatch to prevent replay; finite buffers, ordering and task ownership still apply. Unicast requests and DUB remain subject to current request identity and response timing. `RDM_SUB_DEVICE_ALL` with a unicast UID is not a UID broadcast.

RDM responders have a tight response-start window. Call the dispatch routine immediately, avoid logging and slow operations between receive and dispatch, and keep handlers short. The implementation uses a 2 ms response timing limit based on request completion observation, not an exact wire timestamp. Do not blindly retry a false response result. Custom handlers must use the supplied request lease with `rdm_read_pd_with_lease()` rather than live DMX data. The lease is borrowed during dispatch; do not keep or release it.

RDM parameters can be registered with the DMX driver using functions prefixed with `rdm_register_`. The parameter `RDM_PID_DMX_START_ADDRESS` may therefore be registered with `rdm_register_dmx_start_address()`. Parameter data is owned and initialized by the DMX driver, but users may set the initial value for some parameters using the arguments to the `rdm_register_` functions.

RDM parameters which support GET but do not support SET generally allow users to set the parameter's initial value as the second argument of the `rdm_register_` function. The initial value is set the first time the `rdm_register_` function is called and then the initial value argument is subsequently ignored and may be left `NULL`. RDM parameters which support GET and SET will generally be set to a predefined initial value upon registration and must be manually changed using their corresponding `rdm_set_` function.

The `rdm_register_` functions allow allow users to attach callback functions to PIDs. When a valid request for a parameter is received, the DMX driver will call the callback function after a request is processed. When a callback is called it does not necessarily mean that a response packet has been sent.

```c
void custom_callback(dmx_port_t dmx_num, rdm_header_t *request,
                     rdm_header_t *response, void *context) {
  if (request->pid == RDM_PID_SOFTWARE_VERSION_LABEL) {
    printf("A RDM_PID_SOFTWARE_VERSION_LABEL request was received!\n");
  }
}
```

The arguments in the callback function reflect the RDM header received in the RDM request and the RDM header sent in the response. The DMX port number and a user context is also provided.

```c
void *context = NULL;  // Context not needed for the above callback 
const char *new_software_label = "My Custom Software";
if (rdm_register_software_version_label(DMX_NUM_1, new_software_label, 
                                        custom_callback, context)) {
  printf("A new software version label has been registered!\n");
}
```

If a request for a PID that is not registered is received, the DMX driver will automatically respond with an `RDM_RESPONSE_NACK_REASON` response citing `RDM_NR_UNKNOWN_PID`. Registering a parameters which is already defined will overwrite the previously registered callback, but not the initial parameter value. Parameters which are registered cannot be unregistered.

The RDM standard defines several parameter responses that are required by all RDM compliant responders. These functions are automatically registered when the DMX driver is installed. This is needed to ensure that RDM responders created with this library are compliant with the RDM specification. The following parameters are required per the RDM specification and are therefore automatically registered when installing the DMX driver:

- `RDM_PID_DISC_UNIQUE_BRANCH`
- `RDM_PID_DISC_MUTE`
- `RDM_PID_DISC_UN_MUTE`
- `RDM_PID_DEVICE_INFO`
- `RDM_PID_SOFTWARE_VERSION_LABEL`
- `RDM_PID_IDENTIFY_DEVICE`
- `RDM_PID_DMX_START_ADDRESS` if the device uses a DMX slot.
- `RDM_PID_SUPPORTED_PARAMETERS` if supporting parameters beyond the minimum required set.
- `RDM_PID_PARAMETER_DESCRIPTION` if supporting manufacturer-specific parameters.

The following parameters are not required by the RDM specification but are automatically registered when installing the DMX driver. Parameters are registered in the following order, if there is parameter space available on the DMX driver:

- `RDM_PID_QUEUED_MESSAGE` if specified in the `dmx_config_t`.
- `RDM_PID_MANUFACTURER_LABEL`
- `RDM_PID_DMX_PERSONALITY` if the device uses a DMX slot.
- `RDM_PID_DMX_PERSONALITY_DESCRIPTION` if the device uses a DMX slot.
- `RDM_PID_DEVICE_LABEL`

Parameters which are registered may be get or set using getter and setter functions. Parameters which support the `RDM_CC_GET_COMMAND` command class have a getter function prefixed prefixed with `rdm_get_` and parameters which support `RDM_CC_SET_COMMAND` have a setter function prefixed with `rdm_set_`. Setter functions return `true` if the value was successfully set. Getter functions return the size of the parameter data in bytes or zero on failure.

Some parameters, such as `RDM_PID_DMX_START_ADDRESS` are copied to non-volatile storage to ensure the values are saved after the ESP32 is power-cycled. The values are copied to non-volatile storage when set using the parameter's `rdm_set_` function or after receiving a valid SET request.

```c
uint16_t dmx_start_address;
if (rdm_get_dmx_start_address(DMX_NUM_1, &dmx_start_address) == 0) {
  printf("An error occurred getting the DMX start address.\n");
}

dmx_start_address = 123;
if (!rdm_set_dmx_start_address(DMX_NUM_1, dmx_start_address)) {
  printf("An error occurred setting the DMX start address.\n");
}
```

## Error Handling

Check both the receive result and `dmx_packet_t.err`. The driver may publish an error-marked frame or discard a malformed frame without delivering data. A timeout does not distinguish all causes of absent data (no traffic, a dropped frame, contention or driver state).

- `DMX_OK`: no reception error was recorded for the published frame. Check start code and size separately.
- `DMX_ERR_TIMEOUT`: no frame was obtained within the applicable wait or the receive path could not obtain a frame. A zero-wait empty queue is normal.
- `DMX_ERR_IMPROPER_SLOT`: invalid UART slot/framing or malformed data such as a recognizable malformed DUB response. Do not assume the reported size identifies the exact corrupted byte.
- `DMX_ERR_UART_OVERFLOW`: hardware FIFO overflow caused receive data loss.
- `DMX_ERR_NOT_ENOUGH_SLOTS`: a truncated RDM frame can be reported with this error at BREAK. A legal short DMX frame is not an error simply because the copy limit was larger.

```c
uint8_t data[DMX_PACKET_SIZE_MAX];
dmx_packet_t packet;
size_t n = dmx_receive_dmx(DMX_NUM_1, &packet, sizeof(data), DMX_TIMEOUT_TICK);
if (n > 0 && packet.err == DMX_OK && packet.sc == 0) {
  if (dmx_read(DMX_NUM_1, data, n) == n) {
    // Update only channels present in the received frame.
  }
} else {
  // Apply the application's error/timeout policy. Do not publish stale data as fresh.
}
```

An overlong DMX frame detected before publication is discarded. If trailing bytes are detected only after a 513-byte frame has been published, they are ignored, the internal `rx_dmx_trailing_overlength` diagnostic is incremented once for that frame (saturating), and an internal protocol error is recorded. Already published metadata is not modified. The counter is internal, not a public receive diagnostic API. Pool drops are separate from this counter; there is no guarantee of an error packet for each dropped frame.

For RDM controllers, inspect both the `rdm_ack_t.type` and `.err` fields. `RDM_RESPONSE_TYPE_NONE` represents no accepted response; `RDM_RESPONSE_TYPE_INVALID` represents invalid response activity, including recognizable malformed DUB data when expected. Invalid activity is not a valid UID and is not proof of an electrical collision. Application signal-loss timeouts should be based on the time since the last valid frame.

### Timing Macros

It should be noted that this library does not automatically check for DMX timing errors. This library does provide macros to assist with timing error checking, but it is left to the user to implement such measures. DMX and RDM each have their own timing requirements so macros for checking DMX and RDM are both provided. The following macros can be used to assist with timing error checking.

- `dmx_baud_rate_is_valid()` evaluates to true if the baud rate is valid for DMX.
- `dmx_break_len_is_valid()` evaluates to true if the DMX break duration is valid.
- `dmx_mab_len_is_valid()` evaluates to true if the DMX mark-after-break duration is valid.
- `rdm_baud_rate_is_valid()` evaluates to true if the baud rate is valid for RDM.
- `rdm_break_len_is_valid()` evaluates to true if the RDM break duration is valid.
- `rdm_mab_len_is_valid()` evaluates to true if the RDM mark-after-break duration is valid.

DMX and RDM specify different timing requirements for receivers and transmitters. This library attempts to simplify error checking by combining timing requirements for receiving and transmitting. Therefore there are only the above six timing error checking macros instead of six macros each for receiving and transmitting.

### DMX Start Codes

This library offers the following macro constants for use as DMX start codes. More information about each start code can be found in the DMX standards document or in [dmx/include/types.h](src/dmx/include/types.h).

- `DMX_SC` is the standard DMX null start code.
- `RDM_SC` is the standard Remote Device Management start code.
- `DMX_TEXT_SC` is the ASCII text start code.
- `DMX_TEST_SC` is the test packet start code.
- `DMX_UTF8_SC` is the UTF-8 text packet start code.
- `DMX_ORG_ID_SC` is the organization/manufacturer ID start code.
- `DMX_SIP_SC` is the System Information Packet start code.

Additional macro constants include the following:

- `RDM_SUB_SC` is the sub-start code for Remote Device Management. It is the first byte received after the RDM start code.
- `RDM_PREAMBLE` is not considered a start code but is often the first byte received in an RDM discovery response packet.
- `RDM_DELIMITER` is not considered a start code but is the delimiter byte received at the end of an RDM discovery response preamble.

Some start codes are considered invalid and should not be used in a DMX packet. The validity of the start code can be checked using the macro `dmx_start_code_is_valid()`. If the start code is valid, this macro will evaluate to true. This library does not automatically check for valid start codes. Such error checking is left to the user to implement.

## Additional Considerations

### Using Flash or Disabling Cache

ESP32 flash operations can temporarily disable the flash cache.
Interrupt handlers that execute during this period must use
cache-accessible code and data throughout their complete call paths.

`CONFIG_DMX_ISR_IN_IRAM` requests IRAM placement for driver interrupt
functions and selects applicable GPTimer cache-safe configuration
options. It defaults to enabled.

This setting does not place the complete DMX/RDM driver in IRAM
and does not guarantee cache-disabled operation. Application
callbacks, SDK functions, referenced data and target-specific
interrupt paths must also be considered.

Where cache-disabled operation has not been validated, coordinate
application tasks and gracefully disable the driver before flash
operations that disable the cache. Resume operation afterwards
if appropriate. This interrupts normal DMX/RDM service.

Check the return values of `dmx_driver_disable()` and
`dmx_driver_enable()` and respect driver lifetime and ownership
requirements.

Arduino builds depend on their framework's effective SDK
configuration; do not assume ESP-IDF component defaults apply.

Task-context RDM latency optimization is separate from interrupt
cache safety. The compact eight-function IRAM candidate is
undergoing independent hardware validation and is not part
of this functional baseline.

### Wiring an RS-485 Circuit

DMX is transmitted over RS-485. RS-485 uses twisted-pair, half-duplex, differential signalling to ensure that data packets can be transmitted over large distances. DMX starts as a UART signal which is then driven using an RS-485 transceiver. Because the ESP32 does not have a built-in RS-485 transceiver, it is required for the ESP32 to be wired to a transceiver in most cases.

RS-485 transceivers typically have four data input pins: `RO`, `DI`, `DE`, and `/RE`. `RO` is receiver output. It is the pin that the UART RX pin is connected to so that data may be read from other devices to the ESP32. `DI` is driver input. It is connected to the UART TX pin so that data may be written to other devices from the ESP32. `DE` is driver input enable. Bringing this pin high enables the input on the `DI` pin. `/RE` is receiver output enable. The overline on this pin name indicates that it is active when driven low, and inactive when driven high. Driving this pin low enables the input on the `DI` pin.

Because `DE` and `/RE` enable writing and reading respectively, and because `DE` is active high and `/RE` is active low, these pins are often shorted together. In this example, these pins are wired together and are controlled with one pin on the ESP32. This pin is called the enable pin. It can also be referred to as the RTS pin. The example schematic can be seen below.

![An example RS-485 circuit](media/rs485-ckt.png)

In this example circuit, R1 and R3 are 680 ohms each. Many RS-485 breakout boards set these resistor values to 20k ohm or higher. Such high resistance values are acceptable and should still allow DMX to be written and read.

R2 is the nominal 120-ohm termination resistor across the
differential data pair. Termination must be provided at the
appropriate end of the DMX link. Do not enable a termination
resistor at every intermediate receiver.

For RDM, also follow the controller-side termination and
biasing requirements. Never short the differential data pair
when omitting or disabling a termination resistor.

Many RS-485 chips, such as the [Maxim MAX485](https://datasheets.maximintegrated.com/en/ds/MAX1487-MAX491.pdf) are 3.3v tolerant. This means that it can be controlled with the ESP32 without any additional electrical components. Other RS-485 chips may require 5v data to transmit DMX. In this case, it is required to convert the output of the ESP32 to 5v using a logic level converter.

### Hardware Specifications

ANSI-ESTA E1.11 DMX512-A specifies that DMX devices be electrically isolated from other devices on the DMX bus. In the event of a power surge, the likely worst-case scenario would mean the failure of the RS-485 circuitry and not the entire DMX device. Some DMX devices may function without isolation, but using non-isolated equipment is not recommended.

## To Do

For this fork’s planned releases and validation gates, see [ROADMAP.md](ROADMAP.md). The original upstream project also maintains its [esp_dmx GitHub Projects](https://github.com/users/someweisguy/projects/5) page.

## Appendix

## Extended RDM Functionality

The local registry supports up to 512 sub-devices; controller wire addresses are independent of this limit. Optional `dmx_sub_device_set_index_capacity(port, highest)` accelerates lookup without changing list ownership or enumeration order. Zero selects list-only lookup; allocation failure preserves the previous mode. Small owned dynamic sub-device values (1-4 bytes) may share their parameter allocation.

Classic and enhanced supported-parameter discovery are available. Enhanced pages contain at most 57 complete records; controller fallback to classic occurs only on an initial UNKNOWN_PID. The responder retains its RDM 1.0 advertised profile; this is not a claim of full E1.20-2025 conformance.

ALL SET validates participating values before commit, excludes root and preserves committed RAM values if transmission fails. Flash persistence is separate. Custom transactional handlers must provide non-mutating validation and infallible apply. Use `dmx_parameter_copy_snapshot` for coherent owned values and their generation. See the [transaction and integration contract](docs/Fix22U-RDM-contract.md) for registration, publication and wake requirements.

LANGUAGE SET 0x0000 restores the configured default; additional supported languages must be registered explicitly. DEVICE_INFO uses the addressed sub-device values.

Optional responder timing tracing is configured with `CONFIG_DMX_RDM_TRACE_DEPTH` (0 disables it; 1-64 enables diagnostic storage). Trace builds are not a substitute for trace-free physical timing measurements.

This fork extends the original ESP-DMX RDM implementation with improved sub-device management, parameter registration and receive-buffer handling.

### RDM Sub-device Support

RDM sub-devices allow a single physical RDM device to expose multiple independently addressable logical devices. Each sub-device can maintain its own set of supported parameters and parameter values.

This implementation provides:

- Automatic sub-device creation in contiguous address order; remove in reverse order.
- Independent parameter registration and storage for individual sub-devices.
- Validation of sub-device numbers and registration state.
- Separation of root-device and sub-device parameter handling.
- Support for `RDM_SUB_DEVICE_ROOT` to address the root device.
- ALL SET validates participants before committing values and excludes root. Custom handlers must satisfy the transaction contract.
- Handling of requests addressed to non-existent or unsupported sub-devices.

Sub-device management is handled by the driver. Applications can register parameters for individual sub-devices without implementing their own sub-device creation or parameter-dispatch mechanism.

### Sub-device Addressing

The following standard RDM sub-device addresses are used:

| Constant | Value | Description |
|---|---:|---|
| `RDM_SUB_DEVICE_ROOT` | `0x0000` | Addresses the root device. |
| `RDM_SUB_DEVICE_ALL` | `0xffff` | Addresses all sub-devices where supported by the operation. |
| Individual sub-device | `0x0001`–`0xfffe` | Addresses an individual sub-device. |

GET requests must target the root device or an individual sub-device. `RDM_SUB_DEVICE_ALL` is intended for supported SET operations and must not be used for GET requests.

### Parameter Registration and Access

RDM parameters can be registered for the root device or for individual sub-devices. The driver maintains the association between registered parameters and their respective device context.

When a parameter is registered for a sub-device, the corresponding sub-device is created automatically if necessary.

Incoming requests are validated against the addressed device and its registered parameters. This ensures that parameter access is handled in the correct root-device or sub-device context.

### RDM Receive Buffer Management

Received data is captured in a fixed RX pool. A responder's accepted request is copied into private pending storage, allowing the pool slot to be released before handler dispatch. This protects the request from subsequent receive traffic without holding a READY/LEASED slot during application work. Response-timed requests are additionally checked against current identity and completion observation. Eligible response-free broadcasts can survive a subsequent BREAK, subject to finite capacity, ownership and sequence validation.

See [RDM Responder](#rdm-responder), [RX Buffer Pool Architecture](#rx-buffer-pool-architecture) and the [migration guide](MIGRATION.md).

### Parameter Registration

RDM parameters can be registered for the root device or for individual sub-devices. The driver maintains the association between registered parameters and their respective device context.

When a parameter is registered for a sub-device, the corresponding sub-device is created automatically if necessary. This simplifies application code and avoids requiring a separate sub-device creation step.

The driver validates parameter access against the addressed device and returns the appropriate RDM response when a request targets an invalid or unavailable sub-device.

### Receive Buffer Management

The independent DMX path publishes a driver-owned read snapshot, and the RDM request path retains a separate pending snapshot. Use the public receive/dispatch APIs rather than acquiring raw pool buffers from applications. Internal leases are generation-validated and must not outlive their ownership interval. See [Concurrency and Thread Safety](#concurrency-and-thread-safety).

### LP-UART Support

This fork extends UART support to include the Low-Power UART (LP-UART) peripheral available on the ESP32-C6 and ESP32-H2.

The UART hardware abstraction layer has been adapted to support both conventional UART peripherals (HP-UART) and LP-UART while retaining a shared implementation wherever possible.

The implementation includes:

- LP-UART peripheral identification and initialization.
- Platform-aware interrupt allocation.
- LP-UART register access through the ESP-IDF UART low-level driver interface.
- LP-UART clock management for ESP-IDF 5 and ESP-IDF 6 compatibility.
- Interrupt handling for RX data, BREAK detection and TX events.
- Integration with the shared DMX RX buffer-pool architecture.

The implementation uses the ESP-IDF UART low-level API (`uart_ll_*`) and peripheral definitions to access the appropriate UART hardware.

**Hardware verification status**

The LP-UART implementation has been reviewed against the ESP-IDF peripheral definitions and UART low-level interfaces for ESP32-C6 and ESP32-H2.

The current CI verification covers conventional UART targets. Runtime testing of LP-UART operation still requires physical ESP32-C6 or ESP32-H2 hardware.

### Testing and Verification

#### Historical development verification (v5.0.0 baseline)

The functional baseline for the following historical results is commit
[`791f135f`](https://github.com/KoenBreeman/esp_dmx/commit/791f135ff056286979f97c5ecdae488588de55e5).

- All seven ESP-DMX GitHub Actions workflows passed at this revision,
  including the ESP-IDF build matrix.
- The latest host validation series covers 27 CTest tests per
  compiler, production ISR regressions and targeted autonomous
  TX and RDM serialization tests.
- Two historical short-frame expectations remain known expected
  failures.
- Dedicated ESPHome DMX checks passed. The aggregate ESPHome PR
  CI status remains incomplete because two macOS pytest jobs
  were cancelled.
- ESP-IDF 5.4.3 is the minimum supported SDK.
- Classic ESP32 and ESP32-S3 development firmware has been built
  using ESP-IDF 6.1.1.

The experimental autonomous TX backend remains disabled by
default. It requires separate target-specific timing,
fault-recovery and cache-safety validation.

The compact RDM IRAM optimization remains an independent
candidate. Both instrumented A/B variants compile, with all
eight selected functions verified in IRAM for the optimized
variant. Hardware latency and reliability results remain pending.

Software tests and successful builds do not establish electrical
protocol compliance, sustained hardware reliability or complete
cache-off safety.

The historical results below are retained for traceability.


Historical verification at Fix10 baseline [9d942587](https://github.com/KoenBreeman/esp_dmx/commit/9d942587d342f1ab91ca9b5f462e1817d2d010fb): all six driver workflows passed (RX Pool, RDM Lease, RDM Sub-device, RDM Controller Queue, ISR regression with GCC and Clang, ESP-IDF Build). See the [Actions runs](https://github.com/KoenBreeman/esp_dmx/actions) and [host regression guide](tests/isr_regression/README.md).

The host harness exercises the production UART ISR and real receive, decoder, controller and responder sources with deterministic mocks. Two short-frame B1 assertions are expected failures; strict mode intentionally reports this debt. These tests are not hardware timing or true concurrent-task tests.

| Target | ESP-DMX ESP-IDF 5.3.2 build | ESPHome ESP-IDF 6.1.1 config/compile |
| --- | --- | --- |
| ESP32 | Passed | Passed |
| ESP32-S3 | Passed | Passed |
| ESP32-C3 | Passed | Passed |
| ESP32-C6 | Passed | Not tested in this ESPHome matrix |
| ESP32-H2 | Passed | Not tested in this ESPHome matrix |

The historical ESPHome integration builds listed above used the Fix10 driver SHA and ESPHome 2026.12.0-dev. Builds prove that the tested configuration compiles and links, not that every DMX/RDM path, target or UART variant works on hardware. Runtime validation of latency, loss under load, concurrent DMX/RDM, electrical timing, cache-disabled ISR execution and LP-UART remains pending.

### RDM Controller Improvements

Controller transactions claim logical ownership of the RDM response stream and serialize bus access. The controller releases the bus mutex while waiting for responses, retains transaction ownership and checks response sequence, type, UID and timing as applicable. Start observation and completion observation are distinct; software wait margins are not normative wire limits.

The discovery controller distinguishes accepted responses, no response and recognizable invalid activity. Malformed discovery prefixes, incomplete replies, buffer exhaustion and true collision behaviour still require additional review and hardware testing. Controller and responder consumers must not compete for the same RDM frames.

### RDM Queued Message Retrieval

The controller includes support for retrieving queued RDM messages using `RDM_PID_QUEUED_MESSAGE`.

The `rdm_get_queued_message()` helper retrieves the PID of a queued message and its associated status type. The controller can use this information to request the corresponding parameter data from the responder.

This provides a basis for processing responder status messages and other queued RDM information.

### Error Handling and Recovery

This fork includes additional validation and error-handling measures throughout the DMX and RDM implementation.

### RDM Request Validation

Incoming RDM requests are validated before parameter lookup and processing.

Validation includes:

- RDM command class validation.
- Sub-device address and existence validation.
- Parameter data length validation.
- Parameter definition and supported command class checks.
- Validation of response packet sizes.

Invalid requests are handled using the appropriate RDM NACK reason where a response is permitted.

Examples include:

- `RDM_NR_FORMAT_ERROR` for invalid request formatting.
- `RDM_NR_SUB_DEVICE_OUT_OF_RANGE` for unavailable or invalid sub-devices.
- `RDM_NR_UNKNOWN_PID` for unsupported parameter IDs.
- `RDM_NR_UNSUPPORTED_COMMAND_CLASS` for unsupported command classes.

### Receive and Response Error Handling

The receive and response paths include additional safeguards:

- Protection of received RDM data through RX buffer leasing.
- Cleanup and release of acquired buffers on early-return and error paths.
- Validation of received RDM response headers and checksums.
- Detection of invalid response types and unexpected packet sizes.
- Handling of missing responses and UART receive errors.

These measures help prevent invalid requests, incomplete packets and buffer-management errors from affecting subsequent communication.

### Backward Compatibility

The public `dmx_receive()`, `dmx_receive_num()` and `rdm_send_response()` entry points remain available for existing single-task applications. Receive timing and copy-size semantics have changed; source compatibility does not guarantee identical behaviour. `rdm_send_response_with_lease()` is an internal function in this revision, not a public application API. Custom handler data access uses `rdm_read_pd_with_lease()`.

The new `rx_dmx_only` configuration member and internal layout changes require rebuilding with matching headers. Existing root-device parameter APIs and additive sub-device functionality remain available. See [Migration guide](MIGRATION.md) for concrete examples and migration checks.

### DMX Frame Reception

BREAK arms reception. The UART ISR stages received bytes, identifies the actual first start code, reserves the appropriate pool buffer once and captures the received chunk. A failed reservation drops that frame rather than repeatedly reserving on later interrupts. RDM discovery can be armed without a BREAK in the appropriate controller transaction.

Completed ordinary DMX frames at the 513-byte protocol capacity can be published immediately; short frames normally complete on the next BREAK. Neither the previous DMX frame length nor the application's requested read size establishes a frame boundary. See [Frame completion](#frame-completion).

### RX Buffer Pool Architecture

Each port contains three fixed 513-byte pool buffers (payload storage only; staging, read snapshots and metadata are additional storage). Buffer ownership transitions from FREE to ACTIVE to READY to LEASED and then back to FREE. Abort paths return ACTIVE buffers to FREE. Separate READY rings preserve FIFO order within each traffic class.

| Receive policy | DMX capacity | RDM capacity |
| --- | --- | --- |
| Default (`rx_dmx_only = false`) | Slots 1 and 2, when free | Prefers slot 0, can use slots 1 and 2 when free |
| DMX-only (`rx_dmx_only = true`) | All three slots, when free | Ignored before reservation |

READY and LEASED data are not overwritten by later frames. If the appropriate pool slots are unavailable, the incoming frame can be dropped, with internal accounting. There is no delivered fallback frame. This prevents overwrite, not arbitrary receive loss. A full pool or delayed consumer can still cause losses; keep consumers responsive and use DMX-only mode for ports that never need RDM.

The public receive APIs copy data into driver-owned snapshots and release pool ownership internally. The callback is a readiness hint; counting semaphores and READY queues account for frames internally. Applications should not access the ISR staging buffer or depend on the layout of `dmx_driver_t`.

### Concurrency and Thread Safety

- One independent DMX consumer and one independent RDM request consumer per port, or one mixed consumer instead. Never mix those models.
- `rdm_receive_request()` and `rdm_send_response()` must run on the same task. Call dispatch before the next request receive; that receive abandons an unprocessed pending request.
- Do not consume a controller transaction's RDM response from another task. Bus ownership is distinct from pool ownership; DMX reception does not authorize concurrent transmission.
- Do not call driver functions in the ISR-ready callback. Preserve callback context until successful unregistration, and use only ISR-safe/cache-safe wake mechanisms as applicable.
- The DMX read snapshot is not a multi-consumer queue or a raw buffer lease. Read it before the next snapshot update. Internal lease copies do not extend buffer lifetime.
- Coordinate shutdown with all consumer tasks and callbacks. Do not delete the driver while API calls or leases are outstanding; check return values and retry only when safe.

Internal synchronization reduces races but does not make arbitrary concurrent use safe. Mutex contention, task scheduling and finite capacity still affect reliability and latency.

### Known Limitations

- Short DMX frames normally require a following BREAK. The final short frame on an idle bus may remain pending; two host assertions remain expected failures. There is no speculative idle-based completion.
- A valid-length prefix published at 513 bytes cannot be withdrawn if further bytes arrive later. The driver records trailing overlength internally and ignores further bytes until BREAK. It does not expose a public per-frame late-overlength notification.
- Recognizable malformed DUB activity is distinguished from silence during an expected discovery transaction, but unknown-prefix corruption, incomplete responses, pool exhaustion and electrical collisions require further validation.
- The finite pool and mutex contention can cause frame or RDM request loss; no absolute lossless or hard real-time guarantee is made.
- ESP32/C3/S3/C6/H2 firmware build results do not prove physical timing, cache-disabled ISR behaviour or LP-UART operation on C6/H2. Hardware testing and final independent reviews remain open.
- The tested framework/target combinations are listed above. Older Arduino/IDF versions and other combinations require independent verification.
- Version 5.0.0 is planned but not yet released. Hardware results must identify the exact tested driver and ESPHome revisions. Release remains gated on target validation and RamsetTV measurement review.

### Command Classes

The command class specifies the action of the RDM message. Responders shall always generate a response to `RDM_CC_GET_COMMAND` and `RDM_CC_SET_COMMAND` messages except when the destination UID of the message is a broadcast address. Responders shall not respond to commands sent using broadcast addressing, in order to prevent collisions.

- `RDM_CC_DISC_COMMAND` The packet is an RDM discovery command.
- `RDM_CC_DISC_COMMAND_RESPONSE` The packet is a response to an RDM discovery command.
- `RDM_CC_GET_COMMAND` The packet is an RDM GET request.
- `RDM_CC_GET_COMMAND_RESPONSE` The packet is a response to an RDM GET request.
- `RDM_CC_SET_COMMAND` The packet is an RDM SET request.
- `RDM_CC_SET_COMMAND_RESPONSE` The packet is a response to an RDM SET request.

### NACK Reason Codes

The NACK reason defines the reason that the responder is unable to comply with the request.

- `RDM_NR_UNKNOWN_PID` The responder cannot comply with the request because the message is not implemented in the responder.
- `RDM_NR_FORMAT_ERROR` The responder cannot interpret the request as the controller data was not formatted correctly.
- `RDM_NR_HARDWARE_FAULT` The responder cannot comply due to an internal hardware fault.
- `RDM_NR_PROXY_REJECT` Proxy is not the RDM line master and cannot comply with the message.
- `RDM_NR_WRITE_PROTECT` Set command normally allowed but being blocked currently.
- `RDM_NR_UNSUPPORTED_COMMAND_CLASS` Not valid for command class attempted. May be used where get allowed but set is not supported.
- `RDM_NR_DATA_OUT_OF_RANGE` Value for given parameter out of allowable range or not supported.
- `RDM_NR_BUFFER_FULL` Buffer or queue space currently has no free space to store data.
- `RDM_NR_PACKET_SIZE_UNSUPPORTED` Incoming message exceeds buffer capacity.
- `RDM_NR_SUB_DEVICE_OUT_OF_RANGE` Sub-device is out of range or unknown.
- `RDM_NR_PROXY_BUFFER_FULL` The proxy buffer is full and cannot store any more queued message or status message responses.

### Parameter IDs

The table below lists the Parameter IDs specified by the RDM standard. Parameters which support GET or SET are indicated accordingly. Required parameters are automatically registered by the DMX driver if there is enough parameter space on the DMX driver. PIDs which are currently supported by this library are indicated in the "supported" column by the earliest version of this library which supports the PID.

Parameter                                   | GET | SET |Supported|Notes|
:-------------------------------------------|:---:|:---:|:-------:|:----|
`RDM_PID_DISC_UNIQUE_BRANCH`                | | |v3.1.0|Must be broadcast to all devices. Must be sent to the root sub-device.|
`RDM_PID_DISC_MUTE`                         | | |v3.1.0|Must be sent to the root sub-device.|
`RDM_PID_DISC_UN_MUTE`                      | | |v3.1.0|Must be sent to the root sub-device.|
`RDM_PID_PROXIED_DEVICES`                   |✔️| |      |Must be sent to the root sub-device.|
`RDM_PID_PROXIED_DEVICE_COUNT`              |✔️| |      |Must be sent to the root sub-device.|
`RDM_PID_COMMS_STATUS`                      |✔️|✔️|      |Must be sent to the root sub-device.|
`RDM_PID_QUEUED_MESSAGE`                    |✔️| |v4.0.0|Must be sent to the root sub-device.|
`RDM_PID_STATUS_MESSAGE`                    |✔️| |      |Must be sent to the root sub-device.|
`RDM_PID_STATUS_ID_DESCRIPTION`             |✔️| |      |Must be sent to the root sub-device.|
`RDM_PID_CLEAR_STATUS_ID`                   | |✔️|      | |
`RDM_PID_SUB_DEVICE_STATUS_REPORT_THRESHOLD`|✔️|✔️|      |Must **not** be sent to the root sub-device.|
`RDM_PID_SUPPORTED_PARAMETERS`              |✔️| |v4.0.0|Support required only if supporting parameters beyond the minimum required set.|
`RDM_PID_PARAMETER_DESCRIPTION`             |✔️| |v4.0.0|Must be sent to the root sub-device. Support required for manufacturer-specific PIDs exposed in `RDM_PID_SUPPORTED_PARAMETERS`.|
`RDM_PID_DEVICE_INFO`                       |✔️| |v3.1.0| |
`RDM_PID_PRODUCT_DETAIL_ID_LIST`            |✔️| |      | |
`RDM_PID_DEVICE_MODEL_DESCRIPTION`          |✔️| |v4.1.0| |
`RDM_PID_MANUFACTURER_LABEL`                |✔️| |v4.0.0| |
`RDM_PID_DEVICE_LABEL`                      |✔️|✔️|v3.1.0| |
`RDM_PID_FACTORY_DEFAULTS`                  |✔️|✔️|      | |
`RDM_PID_LANGUAGE_CAPABILITIES`             |✔️| |      | |
`RDM_PID_LANGUAGE`                          |✔️|✔️|v4.1.0| |
`RDM_PID_SOFTWARE_VERSION_LABEL`            |✔️| |v3.1.0| |
`RDM_PID_BOOT_SOFTWARE_VERSION_ID`          |✔️| |      | |
`RDM_PID_BOOT_SOFTWARE_VERSION_LABEL`       |✔️| |      | |
`RDM_PID_DMX_PERSONALITY`                   |✔️|✔️|      | |
`RDM_PID_DMX_PERSONALITY_DESCRIPTION`       |✔️| |      | |
`RDM_PID_DMX_START_ADDRESS`                 |✔️|✔️|v3.1.0|Support required if device uses a DMX slot.|
`RDM_PID_SLOT_INFO`                         |✔️| |      | |
`RDM_PID_SLOT_DESCRIPTION`                  |✔️| |      | |
`RDM_PID_DEFAULT_SLOT_VALUE`                |✔️| |      | |
`RDM_PID_SENSOR_DEFINITION`                 |✔️| |v4.1.0| |
`RDM_PID_SENSOR_VALUE`                      |✔️|✔️|v4.0.0| |
`RDM_PID_RECORD_SENSORS`                    | |✔️|v4.0.0| |
`RDM_PID_DEVICE_HOURS`                      |✔️|✔️|v4.1.0|Some devices may not support RDM SET requests. Support for SET may be disabled using the ESP-IDF Kconfig.|
`RDM_PID_LAMP_HOURS`                        |✔️|✔️|v4.1.0| |
`RDM_PID_LAMP_STRIKES`                      |✔️|✔️|      | |
`RDM_PID_LAMP_STATE`                        |✔️|✔️|      | |
`RDM_PID_LAMP_ON_MODE`                      |✔️|✔️|      | |
`RDM_PID_DEVICE_POWER_CYCLES`               |✔️|✔️|      | |
`RDM_PID_DISPLAY_INVERT`                    |✔️|✔️|      | |
`RDM_PID_DISPLAY_LEVEL`                     |✔️|✔️|      | |
`RDM_PID_PAN_INVERT`                        |✔️|✔️|      | |
`RDM_PID_TILT_INVERT`                       |✔️|✔️|      | |
`RDM_PID_PAN_TILT_SWAP`                     |✔️|✔️|      | |
`RDM_PID_REAL_TIME_CLOCK`                   |✔️|✔️|      | |
`RDM_PID_IDENTIFY_DEVICE`                   |✔️|✔️|v3.1.0| |
`RDM_PID_RESET_DEVICE`                      | |✔️|v4.1.0| |
`RDM_PID_POWER_STATE`                       |✔️|✔️|      | |
`RDM_PID_PERFORM_SELFTEST`                  |✔️|✔️|      | |
`RDM_PID_SELF_TEST_DESCRIPTION`             |✔️| |      | |
`RDM_PID_CAPTURE_PRESET`                    | |✔️|      | |
`RDM_PID_PRESET_PLAYBACK`                   |✔️|✔️|      | |

### Product Categories

Devices shall report a product category based on the product's primary function.

- `RDM_PRODUCT_CATEGORY_NOT_DECLARED` The product category is not declared.
- `RDM_PRODUCT_CATEGORY_FIXTURE` The product is a fixture intended to create illumination.
- `RDM_PRODUCT_CATEGORY_FIXTURE_ACCESSORY` The product is an add-on to a fixture or projector.
- `RDM_PRODUCT_CATEGORY_PROJECTOR`The product is a light source capable of producing realistic images from another media.
- `RDM_PRODUCT_CATEGORY_ATMOSPHERIC` The product creates atmospheric effects such as haze, fog, or pyrotechnics.
- `RDM_PRODUCT_CATEGORY_DIMMER` The product is for intensity control, specifically dimming equipment.
- `RDM_PRODUCT_CATEGORY_POWER` The product is for power control, other than dimming equipment.
- `RDM_PRODUCT_CATEGORY_SCENIC` The product is a scenic device unrelated to lighting equipment.
- `RDM_PRODUCT_CATEGORY_DATA` The product is a DMX converter, interface, or otherwise part of DMX infrastructure.
- `RDM_PRODUCT_CATEGORY_AV` The product is audio-visual equipment.
- `RDM_PRODUCT_CATEGORY_MONITOR` The product is monitoring equipment.
- `RDM_PRODUCT_CATEGORY_CONTROL` The product is a controller or backup device.
- `RDM_PRODUCT_CATEGORY_TEST` The product is test equipment.
- `RDM_PRODUCT_CATEGORY_OTHER` The product isn't described by any of the other product categories.

### Response Types

Ordinary responses are sent to addressed non-broadcast requests; the conditional DISC_UNIQUE_BRANCH discovery response is the exception to the UID broadcast rule. Response types include:

- `RDM_RESPONSE_TYPE_ACK` indicates that the responder has correctly received the controller message and is acting upon the request.
- `RDM_RESPONSE_TYPE_ACK_OVERFLOW` indicates that the responder has correctly received the controller message and is acting upon the request, but there is more response data available than will fit in a single response packet. To receive the remaining information, controllers are able to send repeated requests to the same PID until the remaining information can fit in a single message.
- `RDM_RESPONSE_TYPE_ACK_TIMER` indicates that the responder is unable to supply the requested GET information or SET confirmation within the required response time. When sending this response, responding devices include an estimated response time that must elapse before the responder can provide the required information.
- `RDM_RESPONSE_TYPE_NACK_REASON` indicates that the responder is unable to reply with the requested GET information or unable to process the specified SET command. Responding devices must include a NACK reason code in their response. NACK reason codes are enumerated in the [appendix](#nack-reason-codes).
- `RDM_RESPONSE_TYPE_NONE` indicates that no response was received.
- `RDM_RESPONSE_TYPE_INVALID` indicates that a response was received, but the response was invalid. This can occur for several reasons including an invalid checksum, or an invalid packet format.
