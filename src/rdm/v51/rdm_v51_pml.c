#include "rdm_v51_pml.h"
#include <string.h>
typedef struct {uint8_t *out;size_t start,cap,total,written;} window_t;
static bool valid(const v51_pml_channel_t *d){return d&&d->owner>=1&&d->owner<=512&&(!d->all_call||d->dynamic);}
static uint16_t pid(const v51_pml_channel_t *d){return (uint16_t)(0x8000u+d->owner);}
static void bytes(window_t *w,const char *s,size_t n){
    for(size_t i=0;i<n;i++,w->total++)if(w->total>=w->start&&w->written<w->cap)
        w->out[w->written++]=(uint8_t)s[i];
}
#define L(w,s) bytes(w,s,sizeof(s)-1)
static void decimal(window_t *w,uint16_t n){
    char b[5];size_t pos=sizeof b;
    do{b[--pos]=(char)('0'+n%10);n/=10;}while(n);
    bytes(w,b+pos,sizeof b-pos);
}
static void json(window_t *w,const v51_pml_channel_t *d){
    L(w,"{\"manufacturer_id\":");decimal(w,d->manufacturer);
    L(w,",\"pid\":");decimal(w,pid(d));L(w,",\"version\":");decimal(w,d->version);
    if(d->word)L(w,",\"name\":\"DMX coarse address (fine = coarse + 1)\"");
    else L(w,",\"name\":\"DMX channel address\"");
    L(w,",\"get_request_subdevice_range\":[");decimal(w,d->owner);
    L(w,"],\"get_response_subdevice_range\":[\"match\"],\"get_request\":[],\"get_response\":{\"type\":\"uint16\",\"ranges\":[{\"minimum\":1,\"maximum\":");
    decimal(w,d->word?511:512);L(w,"}]}");
    if(d->dynamic){
        L(w,",\"set_request_subdevice_range\":[");decimal(w,d->owner);
        if(d->all_call)L(w,",\"broadcast\"");
        L(w,"],\"set_response_subdevice_range\":[\"match\"],\"set_request\":\"get_response\",\"set_response\":[]");
    }
    L(w,"}");
}
bool v51_pml_version(const v51_pml_channel_t *d,uint16_t requested,uint8_t out[4]){
    if(!valid(d)||!out||pid(d)!=requested)return false;
    out[0]=(uint8_t)(requested>>8);out[1]=(uint8_t)requested;
    out[2]=(uint8_t)(d->version>>8);out[3]=(uint8_t)d->version;return true;
}
size_t v51_pml_length(const v51_pml_channel_t *d){
    if(!valid(d))return 0;
    window_t w={0};json(&w,d);return w.total;
}
bool v51_pml_emit(const v51_pml_channel_t *d,uint16_t requested,size_t cur,
    uint8_t out[231],size_t *pdl,size_t *next,bool *final){
    if(!valid(d)||pid(d)!=requested||!out||!pdl||!next||!final||cur==1)return false;
    size_t offset=cur?cur-1:0,prefix=cur?0:2;
    window_t w={.out=out+prefix,.start=offset,.cap=231-prefix};
    json(&w,d);
    if(offset>=w.total||!w.written)return false;
    if(prefix){out[0]=(uint8_t)(requested>>8);out[1]=(uint8_t)requested;}
    *pdl=prefix+w.written;*next=offset+w.written+1;*final=offset+w.written==w.total;return true;
}
