#include "rdm_v52_ipv4.h"
typedef struct {uint8_t get_req,get_min,get_max,set_min,set_max;bool get,set;} shape_t;
static const shape_t shapes[14]={
 {0,0,230,0,0,true,false}, {4,4,36,0,0,true,false},
 {4,10,10,0,0,true,false}, {4,5,5,5,5,true,true},
 {4,5,5,5,5,true,true}, {4,10,10,0,0,true,false},
 {4,9,9,9,9,true,true}, {0,0,0,4,4,false,true},
 {0,0,0,4,4,false,true}, {0,0,0,4,4,false,true},
 {0,8,8,8,8,true,true}, {1,5,5,5,5,true,true},
 {0,1,63,1,63,true,true}, {0,0,231,0,231,true,true}
};
static uint32_t u32(const uint8_t *p){
 return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];
}
static bool valid_id(uint32_t id){return id&&id<=UINT32_C(0xffffff00);}
static bool text(const uint8_t *p,size_t n,bool dns){
 for(size_t i=0;i<n;++i)if(p[i]>127||(dns&&!p[i]))return false;
 return true;
}
static bool host_label(const uint8_t *p,size_t n){
 if(p[0]=='-'||p[n-1]=='-')return false;
 for(size_t i=0;i<n;++i){
  uint8_t c=p[i];
  if(c!='-'&&!(c>='0'&&c<='9')&&!(c>='A'&&c<='Z')&&!(c>='a'&&c<='z'))return false;
 }
 return true;
}
v52_check_t v52_ipv4_shape(uint16_t pid,uint8_t cc,uint16_t sd,v52_phase_t phase,size_t n){
 if(pid<0x700||pid>0x70d)return V52_PID;
 const shape_t *s=&shapes[pid-0x700];
 bool set=cc==0x30;
 if((cc!=0x20&&!set)||(!set&&!s->get)||(set&&!s->set))return V52_CC;
 if(sd>512&&!(set&&sd==65535))return V52_SD;
 if((phase!=V52_REQUEST&&phase!=V52_ACK)||n>231)return V52_LENGTH;
 if(set&&phase==V52_ACK)return n?V52_LENGTH:V52_OK;
 size_t lo=set?s->set_min:phase==V52_REQUEST?s->get_req:s->get_min;
 size_t hi=set?s->set_max:phase==V52_REQUEST?s->get_req:s->get_max;
 if(n<lo||n>hi||(pid==0x700&&phase==V52_ACK&&n%6))return V52_LENGTH;
 return V52_OK;
}
v52_check_t v52_ipv4_check(uint16_t pid,uint8_t cc,uint16_t sd,
                           v52_phase_t phase,const uint8_t *pd,size_t n){
 v52_check_t shape=v52_ipv4_shape(pid,cc,sd,phase,n);
 if(shape!=V52_OK)return shape;
 if(n&&!pd)return V52_LENGTH;
 bool set=cc==0x30;
 if(pid==0x700&&phase==V52_ACK){
  for(size_t i=0;i<n;i+=6){
   if(!valid_id(u32(pd+i)))return V52_VALUE;
   for(size_t j=0;j<i;j+=6)if(u32(pd+j)==u32(pd+i))return V52_VALUE;
  }
 }
 if(pid>=0x701&&pid<=0x709&&n>=4&&!valid_id(u32(pd)))return V52_VALUE;
 if(pid==0x701&&phase==V52_ACK&&!text(pd+4,n-4,false))return V52_VALUE;
 if((pid==0x703||pid==0x704)&&n==5&&pd[4]>1)return V52_VALUE;
 if(pid==0x705&&n==10&&(pd[8]>32||pd[9]>2))return V52_VALUE;
 if(pid==0x706&&n==9&&pd[8]>32)return V52_VALUE;
 if(pid==0x70a&&n==8){
  uint32_t id=u32(pd),route=u32(pd+4);
  if(id&&!valid_id(id))return V52_VALUE;
  if(set&&id&&route)return V52_VALUE;
 }
 if(pid==0x70b&&n&&pd[0]>2)return V52_VALUE;
 if(pid==0x70c&&n&&!host_label(pd,n))return V52_VALUE;
 if(pid==0x70d&&n&&!text(pd,n,true))return V52_VALUE;
 return V52_OK;
}
