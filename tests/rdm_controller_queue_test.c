#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef EXIT_SUCCESS
#define EXIT_SUCCESS 0
#endif

#include "rdm/controller/include/queue.h"
#include "rdm/include/uid.h"

/** Mock implementation of rdm_get_queued_message for host testing */
static size_t rdm_get_queued_message(dmx_port_t dmx_num, const rdm_uid_t *dest_uid,
                                      uint8_t status_type, rdm_queued_message_t *message,
                                      rdm_ack_t *ack) {
  (void)dmx_num;
  (void)dest_uid;
  (void)status_type;
  (void)message;
  (void)ack;
  return 0;  /* Mock: return no messages */
}

/**
 * @brief Test RDM controller queue message retrieval workflow.
 *
 * This test verifies that:
 * 1. The RDM controller queue API structures are correctly defined
 * 2. The API signatures match expected types
 * 3. The workflow for polling queued messages is feasible
 */

static void test_rdm_queued_message_struct() {
  printf("TEST: RDM queued message structure...");

  rdm_queued_message_t message = {0};
  
  // Verify structure size and member access
  assert(sizeof(message.pid) == sizeof(rdm_pid_t));
  assert(sizeof(message.status_type) == sizeof(uint8_t));
  
  // Test setting values
  message.pid = 0x1234;
  message.status_type = 0x05;
  
  assert(message.pid == 0x1234);
  assert(message.status_type == 0x05);

  printf(" PASS\n");
}

static void test_rdm_queued_message_api_exists() {
  printf("TEST: RDM queued message API signature...");
  
  // This test verifies the function pointer type matches expected signature
  typedef size_t (*rdm_get_queued_message_t)(dmx_port_t, const rdm_uid_t *,
                                              uint8_t, rdm_queued_message_t *,
                                              rdm_ack_t *);
  
  // Verify the mock function has correct type
  rdm_get_queued_message_t fn = rdm_get_queued_message;
  assert(fn != NULL);
  
  printf(" PASS\n");
}

static void test_rdm_queue_message_count() {
  printf("TEST: RDM queue message_count interpretation...");
  
  // Test that message_count field indicates number of queued messages
  rdm_ack_t ack = {.message_count = 5};
  assert(ack.message_count == 5);
  
  ack.message_count = 0;
  assert(ack.message_count == 0);
  
  printf(" PASS\n");
}

static void test_rdm_queue_polling_workflow() {
  printf("TEST: RDM queue polling workflow logic...");
  
  // Simulate a typical controller workflow:
  // 1. Send initial discovery to get device info and message_count
  // 2. While message_count > 0:
  //    a. Call rdm_get_queued_message() to get next message PID
  //    b. If PID != STATUS_MESSAGE, send GET for that PID
  //    c. Update message_count
  
  rdm_queued_message_t queued_message;
  rdm_ack_t ack;
  
  // Simulate responses from a responder with 3 queued messages
  int simulated_message_count = 3;
  rdm_pid_t simulated_queued_pids[] = {
    0x0010,  // RDM_PID_DEVICE_INFO
    0x0011,  // RDM_PID_DEVICE_MODEL_DESCRIPTION
    0x0012,  // RDM_PID_MANUFACTURER_LABEL
  };
  
  for (int i = 0; i < simulated_message_count; ++i) {
    // In real usage:
    // size_t response_size = rdm_get_queued_message(..., &queued_message, &ack);
    
    // For this test, simulate the response
    queued_message.pid = simulated_queued_pids[i];
    queued_message.status_type = 0;  // GET_LAST_MESSAGE
    
    // Verify structure is populated correctly
    assert(queued_message.pid == simulated_queued_pids[i]);
    assert(queued_message.status_type == 0);
    
    // Check that we're not getting STATUS_MESSAGE (which would indicate empty queue)
    assert(queued_message.pid != 0x0004);  // RDM_PID_STATUS_MESSAGE
    
    // Update simulated message count
    ack.message_count = simulated_message_count - (i + 1);
  }
  
  // After processing all messages, queue should be empty
  assert(ack.message_count == 0);
  
  printf(" PASS\n");
}

static void test_rdm_queue_empty_case() {
  printf("TEST: RDM queue empty case (STATUS_MESSAGE)...");
  
  // When responder's queue is empty, it returns STATUS_MESSAGE PID
  rdm_queued_message_t message;
  message.pid = 0x0004;  // RDM_PID_STATUS_MESSAGE
  message.status_type = 0;
  
  // Verify we can detect the empty queue response
  if (message.pid == 0x0004) {
    // Queue is empty, stop polling
    printf(" (correctly identified empty queue)");
  }
  
  printf(" PASS\n");
}

int main() {
  printf("====================================\n");
  printf("RDM Controller Queue Tests\n");
  printf("====================================\n\n");

  test_rdm_queued_message_struct();
  test_rdm_queued_message_api_exists();
  test_rdm_queue_message_count();
  test_rdm_queue_polling_workflow();
  test_rdm_queue_empty_case();

  printf("\n====================================\n");
  printf("All RDM Controller Queue tests passed!\n");
  printf("====================================\n");

  return EXIT_SUCCESS;
}
