#pragma once
#include "rdm/controller/include/utils.h"
#ifdef __cplusplus
extern "C" {
#endif
#include "rdm_v51_transaction.h"
typedef struct {
  void *ctx;
  bool (*validate)(void *,const v51_tx_action_t *,const v51_tx_reply_t *);
  bool (*queue_sink)(void *,const v51_tx_reply_t *);
  bool (*correlate)(void *,const v51_tx_action_t *,const v51_tx_reply_t *);
  uint64_t (*clock_us)(void *);
} v51_native_controller_ops_t;
bool v51_native_execute(dmx_port_t port,v51_tx_engine_t *engine,
    const v51_tx_action_t *action,rdm_raw_reply_t *workspace,
    const v51_native_controller_ops_t *ops);
#ifdef __cplusplus
}
#endif
