#include "rdm_v51_continuation.h"
#include <string.h>
static void reset(v51_cont_t *c){
    uint64_t next=c->next_token;memset(c,0,sizeof(*c));c->next_token=next;
}
static bool same(const v51_cont_t *c,const v51_cont_key_t *k){
    const v51_cont_key_t *a=&c->key;
    return a->source_uid==k->source_uid && a->target_uid==k->target_uid && a->generation==k->generation &&
        a->sd==k->sd && a->pid==k->pid && a->port==k->port && a->cc==k->cc &&
        a->pdl==k->pdl && (!k->pdl || !memcmp(c->request_copy,k->pd,k->pdl));
}
bool v51_cont_open(v51_cont_t *c,const v51_cont_key_t *k,uint64_t now,uint64_t deadline,size_t *cursor){
    if(!c||!k||!cursor||c->pending||k->pdl>231||(k->pdl&&!k->pd)||
       k->cc!=0x20||!k->port||deadline<=now)return false;
    if(!c->active||now>=c->deadline_us||!same(c,k)){
        reset(c);c->key=*k;c->active=true;c->deadline_us=deadline;
        if(k->pdl)memcpy(c->request_copy,k->pd,k->pdl);
        c->key.pd=c->request_copy;
    }
    *cursor=c->cursor;return true;
}
bool v51_cont_stage(v51_cont_t *c,size_t next,bool final,uint64_t now,uint64_t *token){
    if(!c||!token||!c->active||c->pending||now>=c->deadline_us||
       next<c->cursor||(!final&&next==c->cursor)||c->next_token==UINT64_MAX)return false;
    c->staged_cursor=next;c->staged_final=final;c->pending=true;c->token=++c->next_token;*token=c->token;return true;
}
bool v51_cont_complete(v51_cont_t *c,uint64_t token,bool done,uint64_t now){
    if(!c||!c->pending||c->token!=token)return false;
    if(!done||c->staged_final||now>=c->deadline_us)reset(c);
    else {c->cursor=c->staged_cursor;c->pending=false;c->token=0;}
    return true;
}
bool v51_cont_abort(v51_cont_t *c){if(!c||c->pending)return false;reset(c);return true;}
