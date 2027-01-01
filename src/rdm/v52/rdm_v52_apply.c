#include "rdm_v52_apply.h"
#include <string.h>
#define SET_MASK UINT16_C(0x3fd8)
static bool init(v52_apply_job_t *j,const v52_apply_ops_t *ops,
                 bool (*finish)(void *,uint64_t,v52_owner_result_t)){
 if(!j||j->state!=V52_JOB_EMPTY||!ops||!ops->begin||!ops->execute||!ops->verify||!ops->restore||
    !ops->verify_restored||(!!ops->end==!!finish)||!ops->set_mask||(ops->set_mask&~SET_MASK))return false;
 *j=(v52_apply_job_t){.ops=*ops,.finish=finish};return true;
}
bool v52_apply_init(v52_apply_job_t *j,const v52_apply_ops_t *ops){
 return init(j,ops,NULL);
}
bool v52_apply_init_durable(v52_apply_job_t *j,const v52_apply_ops_t *ops,
                            bool (*finish)(void *,uint64_t,v52_owner_result_t)){
 return finish&&init(j,ops,finish);
}
bool v52_apply_submit(v52_apply_job_t *j,uint64_t token,uint16_t pid,uint16_t sd,
                       const uint8_t *pd,size_t n,bool broadcast){
 if(!j||!token||j->state!=V52_JOB_EMPTY||broadcast||sd||
    v52_ipv4_check(pid,0x30,sd,V52_REQUEST,pd,n)!=V52_OK||
    !(j->ops.set_mask&V52_PID_BIT(pid)))return false;
 if(n)memcpy(j->pd,pd,n);
 j->response_token=token;j->pid=pid;j->length=(uint8_t)n;j->state=V52_JOB_READY;return true;
}
bool v52_apply_cancel(v52_apply_job_t *j){
 if(!j||j->state!=V52_JOB_READY)return false;
 j->result=V52_OWNER_CANCELLED;j->state=V52_JOB_TERMINAL;return true;
}
static bool run(v52_apply_job_t *j,bool gate,bool (*allowed)(void *),void *ctx){
 if(!j||j->state!=V52_JOB_READY||!gate)return false;
 j->state=V52_JOB_RUNNING;
 uint64_t ticket=0;
 if(!j->ops.begin(j->ops.ctx,j->pid,j->pd,j->length,&ticket)){
  j->result=V52_OWNER_REJECTED;
 }else if(!ticket){
  // A successful reservation must have an identity. Do not execute, restore,
  // or release an unknown reservation; require owner recovery.
  j->result=V52_OWNER_AMBIGUOUS;
 }else{
  if(allowed&&!allowed(ctx))
   j->result=V52_OWNER_CANCELLED;
  else if(j->ops.execute(j->ops.ctx,ticket)&&j->ops.verify(j->ops.ctx,ticket))
   j->result=V52_OWNER_OK;
  else if(j->ops.restore(j->ops.ctx,ticket)&&j->ops.verify_restored(j->ops.ctx,ticket))
   j->result=V52_OWNER_ROLLED_BACK;
  else j->result=V52_OWNER_AMBIGUOUS;
  if(j->finish){
   if(!j->finish(j->ops.ctx,ticket,j->result))j->result=V52_OWNER_AMBIGUOUS;
  }else j->ops.end(j->ops.ctx,ticket,j->result);
 }
 j->state=V52_JOB_TERMINAL;return true;
}
bool v52_apply_run(v52_apply_job_t *j,bool gate){
 return run(j,gate,NULL,NULL);
}
bool v52_apply_run_guarded(v52_apply_job_t *j,bool (*allowed)(void *),void *ctx){
 return allowed&&run(j,true,allowed,ctx);
}
bool v52_apply_result(const v52_apply_job_t *j,uint64_t *token,v52_owner_result_t *result){
 if(!j||!token||!result||(j->state!=V52_JOB_TERMINAL&&j->state!=V52_JOB_QUARANTINED))return false;
 *token=j->response_token;*result=j->result;return true;
}
static void reset_job(v52_apply_job_t *j){
 v52_apply_ops_t ops=j->ops;
 *j=(v52_apply_job_t){.ops=ops,.finish=j->finish};
}
bool v52_apply_release(v52_apply_job_t *j,uint64_t token,bool accepted){
 if(!j||j->state!=V52_JOB_TERMINAL||!accepted||token!=j->response_token)return false;
 if(j->result==V52_OWNER_AMBIGUOUS)j->state=V52_JOB_QUARANTINED;
 else reset_job(j);
 return true;
}
bool v52_apply_recover(v52_apply_job_t *j,uint64_t token,bool (*prove)(void *,uint64_t),void *ctx){
 if(!j||j->state!=V52_JOB_QUARANTINED||token!=j->response_token||!prove||!prove(ctx,token))return false;
 reset_job(j);
 return true;
}
