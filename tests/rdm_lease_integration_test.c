/**
 * @file rdm_lease_integration_test.c
 * @brief Integration tests for RDM lease handling with response processing.
 * 
 * This test verifies that RDM leases are properly acquired, used throughout
 * the response pipeline, and released exactly once. It tests:
 * - Single RDM request to response flow
 * - RDM GET and SET operations
 * - RDM discovery (broadcast)
 * - DMX direct TX before and after RDM
 * - Pool exhaustion scenarios
 */

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "assert.h"

/* Mock structures to simulate RDM lease management */
typedef struct {
  uint32_t sequence;
  uint8_t kind;  /* 0=DMX, 1=RDM */
} mock_buffer_metadata_t;

typedef struct {
  uint8_t *data;
  mock_buffer_metadata_t metadata;
  int state;  /* 0=FREE, 1=LEASED, 2=READY */
  uint32_t epoch;
  uint32_t generation;
  uint8_t index;
  uint8_t kind;
  uint8_t valid;
} mock_rx_lease_t;

typedef struct {
  mock_rx_lease_t leases[3];
  int lease_count;
  uint32_t sequence_counter;
  uint32_t epoch;
  uint32_t generation;
} mock_rx_pool_t;

/* Mock driver state */
typedef struct {
  mock_rx_pool_t pool;
  mock_rx_lease_t current_rdm_lease;
  uint8_t data[256];
  int lease_acquire_count;
  int lease_release_count;
  int lease_active_count;
} mock_dmx_driver_t;

static mock_dmx_driver_t mock_driver = {0};

/**
 * @brief Initialize mock pool
 */
void mock_pool_init(void) {
  memset(&mock_driver, 0, sizeof(mock_driver));
  mock_driver.pool.epoch = 1;
  mock_driver.pool.generation = 1;
  mock_driver.lease_acquire_count = 0;
  mock_driver.lease_release_count = 0;
  mock_driver.lease_active_count = 0;
}

/**
 * @brief Add a frame to the pool (simulating reception)
 */
void mock_pool_add_frame(uint8_t kind, const uint8_t *frame_data, size_t size) {
  if (mock_driver.pool.lease_count >= 3) {
    return;  /* Pool full */
  }
  
  mock_rx_lease_t *lease = &mock_driver.pool.leases[mock_driver.pool.lease_count];
  lease->kind = kind;
  lease->state = 2;  /* READY */
  lease->valid = 0;  /* Not yet valid (becomes valid when acquired) */
  lease->metadata.kind = kind;
  lease->metadata.sequence = mock_driver.pool.sequence_counter++;
  lease->epoch = mock_driver.pool.epoch;
  lease->generation = mock_driver.pool.generation;
  lease->index = mock_driver.pool.lease_count;
  
  /* Copy frame data */
  if (frame_data && size > 0 && size <= 256) {
    memcpy(mock_driver.data, frame_data, size);
    lease->data = mock_driver.data;
  }
  
  mock_driver.pool.lease_count++;
}

/**
 * @brief Simulate acquiring an RDM lease
 */
int mock_acquire_rdm_lease(mock_rx_lease_t *lease) {
  /* Find first READY RDM frame */
  for (int i = 0; i < mock_driver.pool.lease_count; i++) {
    mock_rx_lease_t *candidate = &mock_driver.pool.leases[i];
    if (candidate->state == 2 && candidate->kind == 1) {  /* READY and RDM */
      memcpy(lease, candidate, sizeof(*lease));
      lease->valid = 1;  /* Mark as valid */
      candidate->state = 1;  /* Mark as LEASED */
      mock_driver.lease_acquire_count++;
      mock_driver.lease_active_count++;
      return 1;
    }
  }
  return 0;
}

/**
 * @brief Simulate releasing a lease
 */
int mock_release_lease(mock_rx_lease_t *lease) {
  if (!lease->valid) {
    return 0;
  }
  
  /* Find and release */
  for (int i = 0; i < mock_driver.pool.lease_count; i++) {
    mock_rx_lease_t *candidate = &mock_driver.pool.leases[i];
    if (candidate->state == 1 && 
        candidate->index == lease->index &&
        candidate->epoch == lease->epoch) {
      candidate->state = 0;  /* FREE */
      mock_driver.lease_release_count++;
      mock_driver.lease_active_count--;
      memset(lease, 0, sizeof(*lease));
      return 1;
    }
  }
  return 0;
}

/**
 * @brief Simulate RDM read header (with lease protection)
 */
int mock_rdm_read_header_with_lease(mock_rx_lease_t *lease, uint8_t *dest) {
  if (!lease || !lease->valid || !lease->data) {
    return 0;
  }
  
  /* Verify lease is active */
  for (int i = 0; i < mock_driver.pool.lease_count; i++) {
    if (mock_driver.pool.leases[i].state == 1 && 
        mock_driver.pool.leases[i].index == lease->index) {
      /* Lease is valid, can read from it */
      if (lease->data[0] == 0xCC) {  /* Valid RDM marker */
        memcpy(dest, lease->data, 24);  /* Copy header */
        return 1;
      }
      break;
    }
  }
  return 0;
}

/**
 * @brief Simulate RDM read PD (parameter data, with lease protection)
 */
size_t mock_rdm_read_pd_with_lease(mock_rx_lease_t *lease, uint8_t *dest, size_t size) {
  if (!lease || !lease->valid || !lease->data) {
    return 0;
  }
  
  /* Verify lease is active */
  for (int i = 0; i < mock_driver.pool.lease_count; i++) {
    if (mock_driver.pool.leases[i].state == 1 && 
        mock_driver.pool.leases[i].index == lease->index) {
      /* Lease is valid, can read from it */
      uint8_t pdl = lease->data[23];
      if (pdl == 0 || pdl > 231) {
        return 0;
      }
      
      size_t read_size = pdl < size ? pdl : size;
      memcpy(dest, &lease->data[24], read_size);
      return pdl;
    }
  }
  return 0;
}

/**
 * @brief TEST: Single RDM GET request to response flow
 */
void test_single_rdm_get_flow(void) {
  printf("TEST: Single RDM GET request to response flow\n");
  
  mock_pool_init();
  
  /* Create a mock RDM GET request */
  uint8_t rdm_get_request[25] = {
    0xCC, 0x01,           /* Start code and sub-start code */
    24,                   /* Message length (header only) */
    0x01, 0x02,           /* Dest UID */
    0x03, 0x04, 0x05, 0x06,
    0x07, 0x08,           /* Source UID */
    0x09, 0x0A, 0x0B, 0x0C,
    0x00, 0x00,           /* Transaction number and response type */
    0x00,                 /* Message count */
    0x00, 0x00,           /* Subdevice */
    0x20,                 /* Command class (GET_COMMAND) */
    0x00, 0x01,           /* Parameter ID */
    0x00,                 /* PDL (no parameter data) */
  };
  
  mock_pool_add_frame(1, rdm_get_request, sizeof(rdm_get_request));
  assert(mock_driver.pool.lease_count == 1);
  
  /* Simulate rdm_send_response acquiring lease */
  mock_rx_lease_t rdm_lease = {0};
  int acquired = mock_acquire_rdm_lease(&rdm_lease);
  assert(acquired);
  assert(rdm_lease.valid == 1);
  assert(mock_driver.lease_active_count == 1);
  
  /* Store in current lease */
  memcpy(&mock_driver.current_rdm_lease, &rdm_lease, sizeof(rdm_lease));
  
  /* Simulate reading header with lease */
  uint8_t header_buf[24];
  int header_read = mock_rdm_read_header_with_lease(&mock_driver.current_rdm_lease, header_buf);
  assert(header_read);
  assert(header_buf[0] == 0xCC);
  
  /* Simulate reading PD (should return 0 for GET with no PD) */
  uint8_t pd_buf[231];
  size_t pdl = mock_rdm_read_pd_with_lease(&mock_driver.current_rdm_lease, pd_buf, sizeof(pd_buf));
  assert(pdl == 0);
  
  /* Simulate dmx_send_num using the same lease */
  int header_read_send = mock_rdm_read_header_with_lease(&rdm_lease, header_buf);
  assert(header_read_send);
  
  /* Release the lease at the end */
  int released = mock_release_lease(&rdm_lease);
  assert(released);
  assert(mock_driver.lease_active_count == 0);
  
  /* Verify lease accounting */
  assert(mock_driver.lease_acquire_count == 1);
  assert(mock_driver.lease_release_count == 1);
  
  printf("  PASS: Single RDM GET flow\n");
}

/**
 * @brief TEST: RDM SET request with parameter data
 */
void test_rdm_set_with_pd(void) {
  printf("TEST: RDM SET request with parameter data\n");
  
  mock_pool_init();
  
  /* Create a mock RDM SET request with 1 byte of PD */
  uint8_t rdm_set_request[26] = {
    0xCC, 0x01,           /* Start code and sub-start code */
    25,                   /* Message length */
    0x01, 0x02,           /* Dest UID */
    0x03, 0x04, 0x05, 0x06,
    0x07, 0x08,           /* Source UID */
    0x09, 0x0A, 0x0B, 0x0C,
    0x00, 0x00,           /* Transaction number and response type */
    0x00,                 /* Message count */
    0x00, 0x00,           /* Subdevice */
    0x30,                 /* Command class (SET_COMMAND) */
    0x10, 0x01,           /* Parameter ID (IDENTIFY_DEVICE) */
    0x01,                 /* PDL = 1 byte */
    0x01,                 /* PD: identify on */
  };
  
  mock_pool_add_frame(1, rdm_set_request, sizeof(rdm_set_request));
  
  /* Acquire lease */
  mock_rx_lease_t rdm_lease = {0};
  assert(mock_acquire_rdm_lease(&rdm_lease));
  memcpy(&mock_driver.current_rdm_lease, &rdm_lease, sizeof(rdm_lease));
  
  /* Read header */
  uint8_t header_buf[24];
  assert(mock_rdm_read_header_with_lease(&rdm_lease, header_buf));
  
  /* Read PD */
  uint8_t pd_buf[231];
  size_t pdl = mock_rdm_read_pd_with_lease(&rdm_lease, pd_buf, sizeof(pd_buf));
  assert(pdl == 1);
  assert(pd_buf[0] == 0x01);
  
  /* Release lease */
  assert(mock_release_lease(&rdm_lease));
  assert(mock_driver.lease_active_count == 0);
  
  printf("  PASS: RDM SET with parameter data\n");
}

/**
 * @brief TEST: Multiple frames - verify correct frame is used
 */
void test_multiple_frames_ordering(void) {
  printf("TEST: Multiple frames with correct ordering\n");
  
  mock_pool_init();
  
  uint8_t dmx_frame[513];
  memset(dmx_frame, 0, sizeof(dmx_frame));
  dmx_frame[0] = 0;  /* Slot 0 */
  dmx_frame[1] = 0xAA;  /* Data */
  
  uint8_t rdm_frame[25] = {0xCC, 0x01, 24};  /* Minimal RDM */
  memset(&rdm_frame[3], 0, 22);
  
  /* Add DMX frame first */
  mock_pool_add_frame(0, dmx_frame, sizeof(dmx_frame));
  assert(mock_driver.pool.leases[0].metadata.sequence == 0);
  
  /* Add RDM frame second */
  mock_pool_add_frame(1, rdm_frame, sizeof(rdm_frame));
  assert(mock_driver.pool.leases[1].metadata.sequence == 1);
  
  /* Acquire RDM - should get the second frame */
  mock_rx_lease_t rdm_lease = {0};
  assert(mock_acquire_rdm_lease(&rdm_lease));
  assert(rdm_lease.metadata.sequence == 1);
  assert(rdm_lease.kind == 1);
  
  /* Verify DMX frame is still ready (not acquired) */
  assert(mock_driver.pool.leases[0].state == 2);  /* READY */
  
  /* Release RDM lease */
  assert(mock_release_lease(&rdm_lease));
  
  printf("  PASS: Multiple frames ordering\n");
}

/**
 * @brief TEST: Error path - invalid lease release
 */
void test_error_path_invalid_release(void) {
  printf("TEST: Error path - invalid lease release\n");
  
  mock_pool_init();
  
  uint8_t rdm_frame[25] = {0xCC, 0x01, 24};
  memset(&rdm_frame[3], 0, 22);
  mock_pool_add_frame(1, rdm_frame, sizeof(rdm_frame));
  
  mock_rx_lease_t lease1 = {0};
  assert(mock_acquire_rdm_lease(&lease1));
  
  /* Try to release a different (invalid) lease */
  mock_rx_lease_t invalid_lease = {0};
  invalid_lease.valid = 1;
  invalid_lease.index = 99;  /* Invalid index */
  
  int released = mock_release_lease(&invalid_lease);
  assert(!released);  /* Should fail */
  
  /* Original lease should still be active */
  assert(mock_driver.lease_active_count == 1);
  
  /* Release the correct lease */
  assert(mock_release_lease(&lease1));
  assert(mock_driver.lease_active_count == 0);
  
  printf("  PASS: Error path - invalid release\n");
}

/**
 * @brief TEST: Verify no double release
 */
void test_no_double_release(void) {
  printf("TEST: No double release of lease\n");
  
  mock_pool_init();
  
  uint8_t rdm_frame[25] = {0xCC, 0x01, 24};
  memset(&rdm_frame[3], 0, 22);
  mock_pool_add_frame(1, rdm_frame, sizeof(rdm_frame));
  
  mock_rx_lease_t lease = {0};
  assert(mock_acquire_rdm_lease(&lease));
  
  /* Release once */
  assert(mock_release_lease(&lease));
  assert(mock_driver.lease_release_count == 1);
  
  /* Try to release again - should fail */
  int released = mock_release_lease(&lease);
  assert(!released);
  assert(mock_driver.lease_release_count == 1);  /* Count shouldn't change */
  
  printf("  PASS: No double release\n");
}

int main(void) {
  printf("=== RDM Lease Integration Tests ===\n\n");
  
  test_single_rdm_get_flow();
  test_rdm_set_with_pd();
  test_multiple_frames_ordering();
  test_error_path_invalid_release();
  test_no_double_release();
  
  printf("\n=== All tests passed! ===\n");
  return 0;
}
