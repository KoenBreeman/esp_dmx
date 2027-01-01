/**
 * @file dmx/include/parameter.h
 * @author Mitch Weisbrod (mitch@theweisbrods.com)
 * @brief This file contains functions which are used for declaring information
 * about DMX devices and parameters. Parameters can include information about
 * DMX start address, DMX personality, DMX footprints, or other information. DMX
 * parameters are closely related to RDM parameters and use RDM parameter IDs.
 * To register RDM parameter definitions, see the
 * rdm/responder/include/parameter.h header.
 */
#pragma once

#include "dmx/include/types.h"
#include "rdm/include/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Optionally index sub-devices 1..highest on one installed port.
 *
 * Call during setup, outside ISR context. Zero disables the index (default).
 * Each slot costs one pointer. Gaps are allowed. Higher addresses continue
 * to use the ordered list. No device is created or removed by this call.
 * A failed allocation leaves the old index (or list-only lookup) intact.
 * Resizing temporarily needs space for both tables.
 *
 * @return false on invalid port, highest > 512, lock or allocation failure.
 */
bool dmx_sub_device_set_index_capacity(dmx_port_t dmx_num, size_t highest);

/**
 * @brief Gets the number of sub-devices that are supported.
 *
 * @param dmx_num The DMX port number.
 * @return The number of supported sub-devices.
 */
int dmx_sub_device_get_count(dmx_port_t dmx_num);

/**
 * @brief Returns true if the sub-device exists.
 *
 * @param dmx_num The DMX port number.
 * @param device_num The sub-device number.
 * @return true if the sub-device exists.
 * @return false if it does not exist.
 */
bool dmx_sub_device_exists(dmx_port_t dmx_num, dmx_device_num_t device_num);

/**
 * @brief Returns true if the parameter exists on the given DMX port and
 * sub-device.
 *
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number.
 * @param pid The parameter ID.
 * @return true if the parameter exists.
 * @return false if the parameter does not exist.
 */
bool dmx_parameter_exists(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                          rdm_pid_t pid);

/**
 * @brief Get the PID of the parameter at a given index.
 *
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number.
 * @param index The index of the parameter to get.
 * @return The PID of the parameter at the index or 0 if the parameter does not
 * exist.
 */
rdm_pid_t dmx_parameter_at(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                           uint32_t index);

/**
 * @brief Get the size of the desired parameter.
 *
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number.
 * @param pid The parameter ID of the desired parameter.
 * @return The size of the parameter.
 */
size_t dmx_parameter_size(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                          rdm_pid_t pid);

/**
 * @brief Get a borrowed pointer to the desired parameter data.
 * @note The pointer must not be retained across concurrent parameter or driver
 * deletion. Use dmx_parameter_copy() for caller-owned, synchronized data.
 *
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number.
 * @param pid The parameter ID of the desired parameter.
 * @return A pointer to the desired parameter or NULL on failure.
 */
void *dmx_parameter_get_data(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                             rdm_pid_t pid);

/**
 * @brief Copies the desired parameter to a destination buffer. Unlike
 * dmx_parameter_get(), this function is thread-safe. Because the parameter is
 * copied to a buffer, updates to the parameter will not affect the copied
 * parameter.
 *
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number.
 * @param pid The parameter ID of the desired parameter.
 * @param[out] destination The destination buffer into which to copy the
 * parameter.
 * @param size The size of the destination buffer.
 * @return The number of bytes that were copied into the destination buffer.
 */
size_t dmx_parameter_copy(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                          rdm_pid_t pid, void *destination, size_t size);

/** One value to copy while holding the same port mutex as ALL SET commits. */
typedef struct {
  rdm_sub_device_t sub_device;
  rdm_pid_t pid;
  void *destination;
  size_t size;
} dmx_parameter_snapshot_item_t;

/**
 * Copy the requested owned values and their generation under one mutex.
 * All destinations are caller-owned and must be disjoint from driver storage.
 * Zero items reads just the generation. False leaves destinations untouched.
 * Borrowed parameter data requires separate application synchronization.
 */
bool dmx_parameter_copy_snapshot(dmx_port_t port,
    const dmx_parameter_snapshot_item_t *items, size_t count,
    uint64_t *generation);

#define DMX_HAS_TRY_SNAPSHOT 1
/** Nonblocking snapshot. Its version also includes registration changes.
 * Compare only with versions from this API on the same installed port. */
bool dmx_parameter_try_snapshot(dmx_port_t port,
    const dmx_parameter_snapshot_item_t *items, size_t count,
    uint64_t *version);

/**
 * @brief Sets the value of a desired parameter.
 *
 * @param dmx_num The DMX port number.
 * @param sub_device The sub-device number.
 * @param pid The parameter ID of the desired parameter.
 * @param[in] source The value to which to set the parameter.
 * @param size The size of the source buffer.
 * @return The number of bytes written to the parameter.
 */
size_t dmx_parameter_set(dmx_port_t dmx_num, rdm_sub_device_t sub_device,
                         rdm_pid_t pid, const void *source, size_t size);

/**
 * @brief Commits any updated non-volatile parameters to non-volatile storage.
 * Because committing non-volatile parameters can take some time, this function
 * commits one parameter per call. Flash I/O runs outside the port mutex.
 * A failed write keeps the pending value available for retry.
 *
 * @param dmx_num The DMX port number.
 * @return The parameter ID of the parameter that was committed or 0 if there
 * are no pending parameters, another write is active, or persistence fails.
 */
rdm_pid_t dmx_parameter_commit(dmx_port_t dmx_num);

#ifdef __cplusplus
}
#endif
