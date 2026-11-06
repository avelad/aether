#include "flipper_nfc_isodep.h"
#include <string.h>
bool flipper_isodep_exchange(void *context,const uint8_t *payload,size_t size,
                             uint8_t *out,size_t capacity,size_t *got){
    flipper_isodep_t *s=context;
    if(!s || !s->frame || !payload || !out || !got || size>4096)return false;
    uint8_t original[14],tx[14],rx[254];
    size_t offset=0,take=size>13?13:size;
    bool chained=take<size;
    original[0]=2|s->sequence|(chained?0x10:0);
    memcpy(original+1,payload,take);memcpy(tx,original,take+1);
    size_t tx_size=take+1,total=0;unsigned retries=0;uint32_t wait=s->fwt_fc;
    if(!wait || wait>6780000)wait=6780000;
    const uint32_t base_wait=wait;
    bool tx_accepted=false;
    for(unsigned round=0;round<1024;round++){
        if(s->stop && *s->stop)return false;
        size_t n=0;
        if(!s->frame(s->context,tx,tx_size,rx,sizeof rx,&n,wait) || !n || n>sizeof rx)return false;
        uint8_t pcb=rx[0];
        if(pcb==0xf2){
            if(n!=2 || !rx[1] || rx[1]>59)return false;
            tx[0]=0xf2;tx[1]=rx[1];tx_size=2;
            uint64_t extended=(uint64_t)base_wait*rx[1];wait=extended>6780000?6780000:(uint32_t)extended;
            continue;
        }
        wait=base_wait;
        if(chained && (pcb&0xfe)==0xa2){
            if(n!=1 || (pcb&1)!=s->sequence)return false;
            s->sequence^=1;offset+=take;take=size-offset;if(take>13)take=13;
            chained=offset+take<size;original[0]=2|s->sequence|(chained?0x10:0);
            memcpy(original+1,payload+offset,take);memcpy(tx,original,take+1);
            tx_size=take+1;retries=0;continue;
        }
        if((pcb&0xfe)==0xb2 && !tx_accepted && retries++<2){
            if(n!=1 || (pcb&1)!=s->sequence)return false;
            memcpy(tx,original,take+1);tx_size=take+1;continue;
        }
        if(chained)return false;
        /* I-block, fixed bit 1 set, no CID/NAD and no reserved high bits. */
        if((pcb&0xee)!=2)return false;
        if((pcb&1)!=s->sequence){
            if(!tx_accepted || retries++>=2)return false;
            tx[0]=0xa2|s->sequence;tx_size=1;continue;
        }
        if(n-1>capacity-total)return false;
        memcpy(out+total,rx+1,n-1);total+=n-1;s->sequence^=1;tx_accepted=true;
        retries=0;
        if(!(pcb&0x10)){*got=total;return true;}
        tx[0]=0xa2|s->sequence;tx_size=1;
    }
    return false;
}

static size_t response_block(flipper_isodep_target_t *target)
{
    size_t count=target->reply_size-target->reply_at;
    if(count>target->frame_limit)count=target->frame_limit;
    target->last[0]=2|target->sequence|
        (target->reply_at+count<target->reply_size?0x10:0);
    memcpy(target->last+1,target->reply+target->reply_at,count);
    target->reply_at+=count;target->sequence^=1;
    return target->last_size=count+1;
}

size_t flipper_isodep_target_frame(flipper_isodep_target_t *target,const uint8_t *rx,size_t length,
                                  uint8_t response[64],flipper_isodep_command_t command,void (*reset)(void *),void *context)
{
    if(!target || !rx || !length || !response)return 0;
    uint8_t pcb=rx[0];
    if(pcb==0xe0 && length==2){
        static const uint16_t fsd[]={16,24,32,40,48,64,96,128,256};
        unsigned index=rx[1]>>4;
        if(index>=sizeof fsd/sizeof *fsd)return 0;
        memset(target,0,sizeof *target);reset(context);
        target->frame_limit=(fsd[index]<64?fsd[index]:64)-3;
        response[0]=2;response[1]=5; /* ATS: FSCI 5, no CID or NAD. */
        return 2;
    }
    if(!target->frame_limit)return 0;
    if(pcb==0xc2 && length==1){memset(target,0,sizeof *target);reset(context);response[0]=pcb;return 1;}
    if((pcb&0xee)==2 && length>1){
        if((pcb&1)==target->sequence){
            if(target->reply_at<target->reply_size || length-1>sizeof target->command-target->command_size)
                return 0;
            memcpy(target->command+target->command_size,rx+1,length-1);target->command_size+=length-1;
            if(pcb&0x10){
                target->last[0]=0xa2|target->sequence;target->last_size=1;target->sequence^=1;
            }else{
                target->reply_size=command(context,target->command,target->command_size,target->reply);
                target->reply_at=0;target->command_size=0;
                if(!target->reply_size || target->reply_size>sizeof target->reply)return 0;
                response_block(target);
            }
        }
    }else if((pcb&0xfe)==0xa2 && length==1){
        if((pcb&1)==target->sequence && target->reply_at<target->reply_size)response_block(target);
        else if(target->reply_at==target->reply_size)return 0;
    }else if((pcb&0xfe)!=0xb2 || length!=1)return 0;
    if(target->last_size)memcpy(response,target->last,target->last_size);
    return target->last_size;
}
