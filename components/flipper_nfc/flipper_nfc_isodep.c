#include "flipper_nfc_isodep.h"
#include <string.h>
bool flipper_isodep_exchange(void *context,const uint8_t *payload,size_t size,
                             uint8_t *out,size_t capacity,size_t *got){
    flipper_isodep_t *s=context;
    if(!s || !s->frame || !payload || !out || !got || size>4096)return false;
    uint8_t original[14],tx[14],rx[254];
    size_t offset=0,take=size>13?13:size;
    bool chained=take<size;
    original[0]=2|s->tx_sequence|(chained?0x10:0);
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
            if(n!=1 || (pcb&1)!=(s->tx_sequence^1))return false;
            s->tx_sequence^=1;offset+=take;take=size-offset;if(take>13)take=13;
            chained=offset+take<size;original[0]=2|s->tx_sequence|(chained?0x10:0);
            memcpy(original+1,payload+offset,take);memcpy(tx,original,take+1);
            tx_size=take+1;retries=0;continue;
        }
        if((pcb&0xfe)==0xb2 && !tx_accepted && retries++<2){
            if(n!=1 || (pcb&1)!=s->tx_sequence)return false;
            memcpy(tx,original,take+1);tx_size=take+1;continue;
        }
        if(chained)return false;
        /* I-block, fixed bit 1 set, no CID/NAD and no reserved high bits. */
        if((pcb&0xee)!=2)return false;
        if((pcb&1)!=s->rx_sequence){
            if(!tx_accepted || retries++>=2)return false;
            tx[0]=0xa2|s->rx_sequence;tx_size=1;continue;
        }
        if(n-1>capacity-total)return false;
        memcpy(out+total,rx+1,n-1);total+=n-1;s->rx_sequence^=1;
        if(!tx_accepted){s->tx_sequence^=1;tx_accepted=true;}
        retries=0;
        if(!(pcb&0x10)){*got=total;return true;}
        tx[0]=0xa2|s->rx_sequence;tx_size=1;
    }
    return false;
}
