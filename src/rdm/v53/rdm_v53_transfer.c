#include "rdm_v53_transfer.h"

static bool abort_transfer(v53_transfer_t *t){
  bool ok=t->ops.abort(t->ops.ctx);
  t->state=ok?V53_IDLE:V53_FAULT;
  t->recovery=ok?V53_RECOVERY_NONE:V53_RECOVERY_ABORT_UNCERTAIN;
  return ok;
}
bool v53_init(v53_transfer_t *t,const v53_ops_t *ops,uint64_t limit,size_t chunk){
  if(!t||t->initialized||!ops||!limit||!chunk||chunk>231||!ops->authorize||!ops->begin||
     !ops->write||!ops->verify||!ops->activate||!ops->abort)return false;
  *t=(v53_transfer_t){.ops=*ops,.limit=limit,.chunk_limit=chunk,.initialized=true};
  return true;
}
bool v53_begin(v53_transfer_t *t,const v53_manifest_t *m,bool gate){
  if(!t||!t->initialized||t->state!=V53_IDLE||!m||!gate||
     !m->id||m->id<=t->last_id||!m->size||m->size>t->limit)return false;
  // The provider may reuse the caller's request buffer during authorization.
  const v53_manifest_t request = *m;
  if(!t->ops.authorize(t->ops.ctx,&request))return false;
  t->manifest=request;t->last_id=request.id;t->offset=0;
  if(!t->ops.begin(t->ops.ctx,&t->manifest)){abort_transfer(t);return false;}
  t->state=V53_RECEIVING;return true;
}
bool v53_write(v53_transfer_t *t,uint64_t id,uint64_t offset,const uint8_t *pd,size_t n,bool gate){
  if(!t||!t->initialized||t->state!=V53_RECEIVING||id!=t->manifest.id||
     !pd||!n||n>t->chunk_limit||offset!=t->offset||n>t->manifest.size-t->offset)return false;
  if(!gate||!t->ops.write(t->ops.ctx,offset,pd,n)){abort_transfer(t);return false;}
  t->offset+=n;return true;
}
bool v53_verify(v53_transfer_t *t,uint64_t id,bool gate){
  if(!t||!t->initialized||t->state!=V53_RECEIVING||id!=t->manifest.id||
     t->offset!=t->manifest.size)return false;
  if(!gate||!t->ops.verify(t->ops.ctx,&t->manifest)){abort_transfer(t);return false;}
  t->state=V53_VERIFIED;return true;
}
bool v53_activate(v53_transfer_t *t,uint64_t id,bool local_authorization,bool gate){
  if(!t||!t->initialized||t->state!=V53_VERIFIED||id!=t->manifest.id||
     !local_authorization||!gate)return false;
  // Activation failure may have changed the boot target. Never retry/abort it.
  if(!t->ops.activate(t->ops.ctx,&t->manifest)){
    t->state=V53_FAULT;t->recovery=V53_RECOVERY_ACTIVATION_UNCERTAIN;return false;
  }
  t->state=V53_COMMITTED;t->recovery=V53_RECOVERY_COMMITTED;return true;
}
bool v53_cancel(v53_transfer_t *t,uint64_t id){
  if(!t||!t->initialized||id!=t->manifest.id||
     (t->state!=V53_RECEIVING&&t->state!=V53_VERIFIED))return false;
  return abort_transfer(t);
}

bool v53_product_init(v53_product_t *p,const v53_ops_t *ops,uint64_t limit,size_t chunk,uint64_t epoch,v53_recovery_proof_t prove){
  if(!p||p->closed||p->core.initialized||!ops||!epoch||!prove)return false;
  v53_transfer_t checked={0};
  if(!v53_init(&checked,ops,limit,chunk)||!prove(ops->ctx,epoch))return false;
  p->core=checked;
  p->epoch=epoch;p->principal=0;return true;
}
static bool product_match(const v53_product_t *p,uint64_t epoch,uint64_t principal){
  return p&&p->core.initialized&&epoch&&epoch==p->epoch&&principal&&principal==p->principal;
}
bool v53_product_begin(v53_product_t *p,uint64_t epoch,uint64_t principal,const v53_manifest_t *m,bool gate){
  if(!p||p->closed||!p->core.initialized||!epoch||epoch!=p->epoch||!principal)return false;
  const uint64_t previous=p->core.last_id;
  if(!v53_begin(&p->core,m,gate)){
    // A failed reservation can consume a new identity while retaining recovery
    // evidence. It does not belong to the previous admitted principal.
    if(p->core.last_id!=previous)p->principal=0;
    return false;
  }
  p->principal=principal;return true;
}
bool v53_product_write(v53_product_t *p,uint64_t epoch,uint64_t principal,uint64_t id,uint64_t offset,const uint8_t *pd,size_t n,bool gate){
  return product_match(p,epoch,principal)&&v53_write(&p->core,id,offset,pd,n,gate);
}
bool v53_product_verify(v53_product_t *p,uint64_t epoch,uint64_t principal,uint64_t id,bool gate){
  return product_match(p,epoch,principal)&&v53_verify(&p->core,id,gate);
}
bool v53_product_activate(v53_product_t *p,uint64_t epoch,uint64_t principal,uint64_t id,bool local,bool gate){
  return product_match(p,epoch,principal)&&v53_activate(&p->core,id,local,gate);
}
bool v53_product_cancel(v53_product_t *p,uint64_t epoch,uint64_t principal,uint64_t id){
  return product_match(p,epoch,principal)&&v53_cancel(&p->core,id);
}

bool v53_product_revoke(v53_product_t *p,uint64_t epoch,uint64_t principal,uint64_t id,bool local){
  if(!local||!product_match(p,epoch,principal)||id!=p->core.manifest.id||
      (p->core.state!=V53_RECEIVING&&p->core.state!=V53_VERIFIED))return false;
  p->principal=0;
  return v53_cancel(&p->core,id);
}

bool v53_product_close(v53_product_t *p){
  if(!p)return false;
  p->closed=true;
  if(!p->core.initialized||p->core.state==V53_IDLE||p->core.state==V53_COMMITTED)return true;
  if(p->core.state==V53_FAULT)return false;
  return v53_product_revoke(p,p->epoch,p->principal,p->core.manifest.id,true);
}

bool v53_product_recover_abort(v53_product_t *p,uint64_t epoch,uint64_t id,v53_abort_proof_t prove){
  if(!p||!p->core.initialized||!epoch||epoch!=p->epoch||!id||id!=p->core.manifest.id||
     p->core.state!=V53_FAULT||p->core.recovery!=V53_RECOVERY_ABORT_UNCERTAIN||
     !prove||!prove(p->core.ops.ctx,epoch,id))return false;
  p->principal=0;
  p->core.state=V53_IDLE;
  p->core.recovery=V53_RECOVERY_NONE;
  return true;
}

bool v53_product_status(const v53_product_t *p,v53_status_t *out){
  if(!p||!p->core.initialized||!out)return false;
  *out=(v53_status_t){.state=p->core.state,.recovery=p->core.recovery,.epoch=p->epoch,
                     .id=p->core.manifest.id,.accepted=p->core.offset,.total=p->core.manifest.size,.closed=p->closed};
  return true;
}

bool v53_product_progress(const v53_product_t *p,uint64_t epoch,uint64_t principal,uint64_t id,
                          bool authorized,v53_status_t *out){
  return authorized&&product_match(p,epoch,principal)&&id&&id==p->core.manifest.id&&v53_product_status(p,out);
}
