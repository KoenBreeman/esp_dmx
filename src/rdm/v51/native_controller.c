/* Candidate insertion in the existing controller task owner, not a new task.
 * Caller has already called v51_tx_take() with measured conservative slack.
 * No lock held across this call except those acquired by native transport.
 * Reply workspace supplied by caller: do not grow the legacy task stack.
 * Queue sink must consume/copy synchronously and never call transport again.
 * Semantic validation and correlation are actual application contracts.
 */
#include "rdm/controller/include/utils.h"
#include "rdm_v51_transaction.h"
#include "native_controller.h"
bool v51_native_execute(dmx_port_t port,v51_tx_engine_t *engine,
    const v51_tx_action_t *action,rdm_raw_reply_t *workspace,
    const v51_native_controller_ops_t *ops) {
  if(!engine||!action||!workspace||!ops||!ops->clock_us||
     !ops->validate||!ops->queue_sink||!ops->correlate||
     engine->in_flight!=action->ticket||!action->ticket) return false;
  const rdm_uid_t uid={.man_id=(uint16_t)(action->uid>>32),
                       .dev_id=(uint32_t)action->uid};
  const rdm_request_t req={.dest_uid=&uid,.sub_device=action->sd,
    .pid=action->pid,.cc=action->cc,.format=action->pdl?"b":NULL,
    .pd=action->pdl?action->pd:NULL,.pdl=action->pdl};
  v51_tx_reply_t reply={.ticket=action->ticket};
  if(rdm_send_request_raw(port,&req,action->flags,workspace)){
    const rdm_header_t *h=&workspace->header;
    reply=(v51_tx_reply_t){.ticket=action->ticket,
      .uid=((uint64_t)h->src_uid.man_id<<32)|h->src_uid.dev_id,
      .pid=h->pid,.sd=h->sub_device,.cc=h->cc,.response_type=h->response_type,
      .message_count=h->message_count,.pd=workspace->pd,.pdl=h->pdl,
      .wire_valid=true,.received_us=(uint64_t)workspace->received_us};
    reply.payload_valid=ops->validate(ops->ctx,action,&reply);
    if(action->poll){
      /* Deliver even matching-tuple events. Rejection means no RPC success. */
      reply.queue_accepted=reply.payload_valid &&
          (reply.response_type==0 ||
           (reply.response_type==2 && reply.pdl==2)) &&
          ops->queue_sink(ops->ctx,&reply);
      reply.correlated=reply.payload_valid&&reply.queue_accepted&&
          ops->correlate(ops->ctx,action,&reply);
    }
  }else reply.no_response=workspace->no_response;
  return v51_tx_complete(engine,&reply,ops->clock_us(ops->ctx));
}
