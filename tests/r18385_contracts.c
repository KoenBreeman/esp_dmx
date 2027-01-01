#include "rdm/v52/rdm_v52_apply.h"
#include "rdm/v53/rdm_v53_transfer.h"
#include "rdm/v54/rdm_v54_route.h"

#include <assert.h>
#include <stdio.h>

#include "../examples/provider_contracts/network.c"
#include "../examples/provider_contracts/firmware.c"
#include "../examples/provider_contracts/gateway.c"

static bool net_begin(void *ctx,uint16_t pid,const uint8_t *pd,size_t size,uint64_t *ticket) {
  (void)ctx;
  assert(pid==0x703&&size==5&&pd[4]==1);
  *ticket=2;
  return true;
}
static bool net_execute(void *ctx,uint64_t ticket) {
  assert(ticket==2);
  ++*(unsigned *)ctx;
  return true;
}
static bool net_verify(void *ctx,uint64_t ticket) {
  (void)ctx;
  return ticket==2;
}
static bool net_finish(void *ctx,uint64_t ticket,v52_owner_result_t result) {
  (void)ctx;
  assert(ticket==2&&result==V52_OWNER_OK);
  return false;
}
static bool net_recover(void *ctx,uint64_t token) {return *(uint64_t *)ctx==token;}
static void network(void) {
  const v52_interface_t interface={.id=2,.type=71};
  uint8_t bytes[231];
  size_t written=0;
  assert(example_list_interfaces(&interface,1,bytes,&written)==V52_OWNER_OK);
  assert(written==6&&memcmp(bytes,(const uint8_t[]){0,0,0,2,0,71},6)==0);
  unsigned executions=0;
  v52_apply_job_t job={0};
  const v52_apply_ops_t ops={.ctx=&executions,.begin=net_begin,.execute=net_execute,
      .verify=net_verify,.restore=net_verify,.verify_restored=net_verify,
      .set_mask=V52_PID_BIT(0x703)};
  const uint8_t pd[]={0,0,0,1,1};
  assert(v52_apply_init_durable(&job,&ops,net_finish));
  assert(v52_apply_submit(&job,11,0x703,0,pd,sizeof(pd),false));
  assert(v52_apply_run(&job,true)&&executions==1);
  uint64_t token;
  v52_owner_result_t result;
  assert(v52_apply_result(&job,&token,&result)&&token==11&&result==V52_OWNER_AMBIGUOUS);
  assert(!v52_apply_release(&job,token,false));
  assert(v52_apply_release(&job,token,true));
  assert(!v52_apply_init_durable(&job,&ops,net_finish)&&!v52_apply_submit(&job,12,0x703,0,pd,sizeof(pd),false));
  uint64_t proof=0;
  assert(!v52_apply_recover(&job,12,net_recover,&proof));
  assert(!v52_apply_recover(&job,token,net_recover,&proof));
  proof=token;
  assert(v52_apply_recover(&job,token,net_recover,&proof));
  assert(v52_apply_init_durable(&job,&ops,net_finish));
  assert(v52_apply_submit(&job,12,0x703,0,pd,sizeof(pd),false)&&executions==1);
}

struct ota_owner {bool activate,abort,recovered;unsigned aborts,proofs;};
static bool ota_pass(void *ctx,const v53_manifest_t *m){(void)ctx;return m->size==1;}
static bool ota_write(void *ctx,uint64_t offset,const uint8_t *data,size_t size) {
  (void)ctx;
  return !offset&&data&&size==1;
}
static bool ota_activate(void *ctx,const v53_manifest_t *m){(void)m;return ((struct ota_owner *)ctx)->activate;}
static bool ota_abort(void *ctx) {
  struct ota_owner *owner=ctx;
  ++owner->aborts;
  return owner->abort;
}
static bool ota_boot(void *ctx,uint64_t epoch){(void)ctx;return epoch==1;}
static bool ota_abort_proof(void *ctx,uint64_t epoch,uint64_t id) {
  struct ota_owner *owner=ctx;
  assert(epoch==1&&id==2);
  ++owner->proofs;
  return owner->recovered;
}
static void firmware(void) {
  for(unsigned test=0;test<4;++test){
    struct ota_owner hardware={.activate=test==3,.abort=test==0};
    const v53_ops_t ops={&hardware,ota_pass,ota_pass,ota_write,ota_pass,ota_activate,ota_abort};
    v53_product_t owner={0};
    const v53_manifest_t image={.id=2,.size=1};
    assert(!v53_product_init(&owner,&ops,1,1,2,ota_boot));
    assert(v53_product_init(&owner,&ops,1,1,1,ota_boot));
    assert(v53_product_begin(&owner,1,3,&image,true));
    v53_status_t status={0};
    assert(!v53_product_progress(&owner,1,4,2,true,&status)&&!status.id);
    assert(v53_product_progress(&owner,1,3,2,true,&status)&&status.id==2&&status.state==V53_RECEIVING);
    if(test>=2){
      uint8_t data=7;
      assert(v53_product_write(&owner,1,3,2,0,&data,1,true));
      assert(v53_product_verify(&owner,1,3,2,true));
      assert(v53_product_activate(&owner,1,3,2,true,true)==(test==3));
    }
    assert(v53_product_close(&owner)==(test==0||test==3));
    assert(v53_product_close(&owner)==(test==0||test==3));
    assert(v53_product_status(&owner,&status)&&status.closed);
    const v53_recovery_t expected[]={V53_RECOVERY_NONE,V53_RECOVERY_ABORT_UNCERTAIN,
                                     V53_RECOVERY_ACTIVATION_UNCERTAIN,V53_RECOVERY_COMMITTED};
    assert(status.recovery==expected[test]&&hardware.aborts==(test<2?1u:0u));
    assert(!v53_product_begin(&owner,1,3,&(v53_manifest_t){.id=3,.size=1},true));
    assert(!v53_product_recover_abort(&owner,2,2,ota_abort_proof));
    assert(!v53_product_recover_abort(&owner,1,3,ota_abort_proof));
    assert(hardware.proofs==0);
    assert(!v53_product_recover_abort(&owner,1,2,ota_abort_proof));
    assert(hardware.proofs==(test==1?1u:0u));
    hardware.recovered=true;
    assert(v53_product_recover_abort(&owner,1,2,ota_abort_proof)==(test==1));
    if(test==1){
      assert(v53_product_close(&owner)&&hardware.aborts==1);
      assert(v53_product_status(&owner,&status)&&status.closed&&status.recovery==V53_RECOVERY_NONE);
      assert(!v53_product_begin(&owner,1,3,&(v53_manifest_t){.id=3,.size=1},true));
    }
  }
  struct ota_owner hardware={.recovered=true};
  const v53_ops_t ops={&hardware,ota_pass,ota_pass,ota_write,ota_pass,ota_activate,ota_abort};
  v53_product_t owner={0};
  const v53_manifest_t image={.id=2,.size=1};
  assert(v53_product_init(&owner,&ops,1,1,1,ota_boot));
  assert(example_stage_image(&owner,1,3,&image,true));
  assert(!v53_product_cancel(&owner,1,3,2));
  assert(example_reconcile_abort(&owner,1,2,ota_abort_proof));
  assert(!v53_product_progress(&owner,1,3,2,true,&(v53_status_t){0}));
  assert(!v53_product_begin(&owner,1,3,&image,true));
  assert(v53_product_begin(&owner,1,3,&(v53_manifest_t){.id=3,.size=1},true));
}

struct collector {v54_route_ticket_t *ticket;bool ready;unsigned calls;};
static bool collect(void *ctx,uint64_t generation,uint16_t endpoint,const v51_tx_slot_t *slot) {
  struct collector *sink=ctx;
  assert(generation==1&&endpoint==2&&slot->id==sink->ticket->id);
  assert(!v54_cancel_route(sink->ticket)&&!v54_collect_route(sink->ticket,collect,sink,NULL,NULL));
  ++sink->calls;
  return sink->ready;
}
static bool reconcile(void *ctx,const v51_tx_slot_t *slot) {return *(uint64_t *)ctx==slot->id;}
static void gateway(void) {
  const uint64_t uid=UINT64_C(0x000100000001);
  uint64_t storage[2];
  v54_pinned_t inventory={.storage=storage,.capacity=2};
  assert(v54_publish_inventory(&inventory,2,&uid,1));
  v51_owner_t owner;
  v51_owner_entry_t entry;
  v51_tx_slot_t slot;
  assert(v51_owner_init(&owner,&slot,1,&entry,1));
  owner.generation=1;
  entry=(v51_owner_entry_t){.uid=uid,.seen_generation=1,.present=true};
  uint8_t data[2];
  const v51_tx_request_t request={.uid=uid,.pid=0xf0,.cc=0x20,.deadline_us=1000,
      .poll_interval_us=10,.max_requests=1,.wire_cost_us=10,.result=data,.result_capacity=2};
  v54_route_ticket_t first={0},second={0};
  struct collector sink={.ticket=&first};
  assert(!v54_admit_route(&first,&owner,&inventory,2,2,&request,0,1)&&!inventory.pins);
  assert(!v54_admit_route(&first,&owner,&inventory,1,3,&request,0,1)&&!inventory.pins);
  assert(example_begin_read(&first,&owner,&inventory,1,2,&request,1));
  const uint64_t replacement=uid+1;
  assert(!v54_publish_inventory(&inventory,2,&replacement,1));
  assert(v54_publish_inventory(&inventory,2,&uid,1));
  assert(!v54_admit_route(&first,&owner,&inventory,1,2,&request,0,1));
  assert(!v54_admit_route(&second,&owner,&inventory,1,2,&request,0,1)&&inventory.pins==1);
  assert(v54_cancel_route(&first)&&!v54_collect_route(&first,collect,&sink,NULL,NULL));
  assert(first.owner==&owner&&inventory.pins==1&&sink.calls==1);
  sink.ready=true;
  assert(example_collect_read(&first,collect,&sink,NULL,NULL)&&!inventory.pins&&sink.calls==2);
  assert(!v54_collect_route(&first,collect,&sink,NULL,NULL));
  assert(v54_admit_route(&first,&owner,&inventory,1,2,&request,0,2));
  v51_tx_action_t action;
  assert(v51_tx_take(&owner.tx,2,100,&action));
  assert(v51_tx_complete(&owner.tx,&(v51_tx_reply_t){.ticket=action.ticket},2));
  assert(!v54_collect_route(&first,collect,&sink,NULL,NULL)&&inventory.pins==1&&sink.calls==2);
  uint64_t proof=0;
  assert(!v54_collect_route(&first,collect,&sink,reconcile,&proof));
  proof=first.id;
  assert(v54_collect_route(&first,collect,&sink,reconcile,&proof)&&!inventory.pins&&sink.calls==3);
  const uint64_t invalid[]={uid,uid};
  assert(!v54_publish_inventory(&inventory,2,invalid,2));
  assert(!v54_publish_inventory(&inventory,2,NULL,1));
  assert(inventory.view.generation==1&&inventory.view.responders.uids[0]==uid);
  assert(v54_publish_inventory(&inventory,2,&replacement,1));
  assert(inventory.view.generation==2&&inventory.view.responders.change==1);
  assert(!v54_admit_route(&first,&owner,&inventory,1,2,&request,0,3)&&!inventory.pins);
}

int main(void) {
  network();puts("PASS standalone network durability and recovery");
  firmware();puts("PASS standalone firmware lifecycle and recovery status");
  gateway();puts("PASS standalone gateway admission, cancellation and ownership");
}
