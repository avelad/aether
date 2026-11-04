/* Magic Gen1/Gen4 wire operations. Reference: official Flipper NFC Magic
 * 55328b486971e49078a955a7c086e4463fa6843b; adapted with explicit wire offsets,
 * checked lengths, zero-padded Type-2 pages and read-back verification. */
#include "flipper_nfc_magic.h"
#include <string.h>

static bool stopped(const flipper_magic_io_t *io) {return io->stop && *io->stop;}
static bool frame(const flipper_magic_io_t *io,const uint8_t *tx,size_t bits,bool standard,
                  uint8_t *rx,size_t cap,size_t *received) {
    *received=0;
    return !stopped(io) && io->exchange && io->exchange(io->context,tx,bits,standard,rx,cap,received) && *received<=cap*8;
}
static bool ack(const flipper_magic_io_t *io,const uint8_t *tx,size_t bits,bool standard) {
    uint8_t rx[2];size_t got;
    return frame(io,tx,bits,standard,rx,sizeof rx,&got) && got==4 && (rx[0]&15)==10;
}
static int ul_type(const board_nfc_tag_t *tag) {
    if(tag->ultralight_identified && tag->ultralight_type<12)return tag->ultralight_type;
    nfc_t2t_geometry_t g;
    if(nfc_t2t_geometry(tag->version,&g))return g.pages==45?5:g.pages==135?6:7;
    return -1;
}
bool flipper_magic_source_valid(const board_nfc_tag_t *t,const uint8_t *data,size_t length) {
    if(!t || !data || t->kind!=BOARD_NFC_A || (t->uid_len!=4 && t->uid_len!=7))return false;
    if(t->type==BOARD_NFC_T_CLASSIC) {
        if(t->block_size!=16 || length!=(size_t)t->blocks*16 ||
           !nfc_classic_complete(t->valid_blocks,t->blocks,t->key_a_mask,t->key_b_mask) ||
           memcmp(t->uid,data,t->uid_len))return false;
        if(t->uid_len==4 && (data[0]^data[1]^data[2]^data[3])!=data[4])return false;
        for(unsigned s=0;s<nfc_classic_sectors(t->blocks);s++) {
            unsigned b=nfc_classic_first(s)+nfc_classic_sector_blocks(s)-1;
            if(!nfc_classic_acl_valid(data+b*16))return false;
        }
        return true;
    }
    static const uint16_t pages[]={16,42,48,20,41,45,135,231};
    int type=ul_type(t);
    if(length<12 || memcmp(t->uid,data,3) || memcmp(t->uid+3,data+4,4) ||
       data[3]!=(uint8_t)(0x88^t->uid[0]^t->uid[1]^t->uid[2]) ||
       data[8]!=(uint8_t)(t->uid[3]^t->uid[4]^t->uid[5]^t->uid[6]))return false;
    return t->type==BOARD_NFC_T_ULTRALIGHT && t->uid_len==7 && type>=0 && type<8 &&
        t->block_size==4 && t->blocks==pages[type] && length==(size_t)pages[type]*4;
}
bool flipper_magic_gen1_open(const flipper_magic_io_t *io,bool gen1b,board_nfc_tag_t *tag) {
    const uint8_t wake=0x40,access=0x43,read[]={0x30,0};uint8_t block[16];size_t got;
    if(!ack(io,&wake,7,false) || (!gen1b && !ack(io,&access,8,false)) ||
       !frame(io,read,16,true,block,sizeof block,&got) || got!=128)return false;
    if((block[0]^block[1]^block[2]^block[3])!=block[4])return false;
    memset(tag,0,sizeof *tag);tag->kind=BOARD_NFC_A;tag->type=BOARD_NFC_T_CLASSIC;
    tag->uid_len=4;memcpy(tag->uid,block,4);tag->sak=block[5];
    tag->atqa=block[6]|((uint16_t)block[7]<<8);tag->block_size=16;
    tag->blocks=tag->sak==0x18?256:tag->sak==9?20:64;
    return true;
}
static bool gen4(const flipper_magic_io_t *io,const uint8_t password[4],uint8_t command,
                 const uint8_t *data,size_t size,uint8_t *rx,size_t cap,size_t *got) {
    uint8_t tx[40];if(size>sizeof tx-6)return false;
    tx[0]=0xcf;memcpy(tx+1,password,4);tx[5]=command;if(size)memcpy(tx+6,data,size);
    if(!frame(io,tx,(size+6)*8,true,rx,cap,got) || *got%8)return false;
    *got/=8;return true;
}
bool flipper_magic_gen4_probe(const flipper_magic_io_t *io,const uint8_t password[4],board_nfc_magic_target_t *t) {
    uint8_t revision[5],config[32];size_t got;
    /* Revision first: C6 can modify configuration on defective GTU revisions. */
    if(!gen4(io,password,0xcc,NULL,0,revision,sizeof revision,&got) || got!=5)return false;
    if(!gen4(io,password,0xc6,NULL,0,config,sizeof config,&got) || (got!=30 && got!=32))return false;
    if(config[0]>1 || config[1]>2 || config[7]>16 || config[27]>3 || config[29]>2)return false;
    memcpy(t->config,config,got);t->config_size=got;memcpy(t->revision,revision,5);t->kind=BOARD_NFC_MAGIC_GEN4;
    return true;
}
bool flipper_magic_gen2_ats(const uint8_t *ats,size_t size) {
    /* Native standard-frame RX strips CRC. These complete ATS fingerprints
     * appear in independent Proxmark magic-card notes and Flipper's scanner. */
    const uint8_t a[]={9,0x78,0,0x91,2,0xda,0xbc,0x19,0x10};
    const uint8_t b[]={13,0x78,0,0x71,2,0x88,0x49,0xa1,0x30,0x20,0x15,6,8};
    return (size==sizeof a && !memcmp(ats,a,size)) || (size==sizeof b && !memcmp(ats,b,size));
}
static bool gen1_write(const flipper_magic_io_t *io,unsigned block,const uint8_t data[16]) {
    const uint8_t write[]={0xa0,block},read[]={0x30,block};uint8_t rx[16];size_t got;
    return ack(io,write,16,true) && ack(io,data,128,true) &&
        frame(io,read,16,true,rx,sizeof rx,&got) && got==128 && !memcmp(rx,data,16);
}
static bool gen4_write(const flipper_magic_io_t *io,const uint8_t password[4],unsigned block,
                       const uint8_t *data,size_t length) {
    uint8_t payload[17]={0},rx[16];size_t got;
    payload[0]=block;if(length>16 || block>255)return false;memcpy(payload+1,data,length);
    if(!gen4(io,password,0xcd,payload,sizeof payload,rx,sizeof rx,&got) || got!=2)return false;
    return gen4(io,password,0xce,payload,1,rx,sizeof rx,&got) && got==16 && !memcmp(rx,payload+1,16);
}
static void verified(const flipper_magic_io_t *io) {if(io->verified)(*io->verified)++;}
bool flipper_magic_clone_raw(const flipper_magic_io_t *io,const board_nfc_magic_target_t *target,
    const uint8_t password[4],const board_nfc_tag_t *source,const uint8_t *data,size_t length) {
    if(!io || !target || !password || !flipper_magic_source_valid(source,data,length))return false;
    if(io->verified)*io->verified=0;
    bool classic=source->type==BOARD_NFC_T_CLASSIC;
    if(target->kind==BOARD_NFC_MAGIC_GEN1A || target->kind==BOARD_NFC_MAGIC_GEN1B) {
        if(!classic || source->uid_len!=4 || target->tag.blocks!=source->blocks)return false;
        board_nfc_tag_t live;
        if(!flipper_magic_gen1_open(io,target->kind==BOARD_NFC_MAGIC_GEN1B,&live) ||
           memcmp(live.uid,target->tag.uid,4))return false;
        if(io->total)*io->total=source->blocks;
        for(unsigned n=1;n<=source->blocks;n++) {
            unsigned block=n==source->blocks?0:n;
            if(!gen1_write(io,block,data+block*16))return false;
            verified(io);
        }
        return true;
    }
    if(target->kind!=BOARD_NFC_MAGIC_GEN4)return false;
    uint8_t config[30]={0},rx[32];size_t got;
    config[0]=classic?0:1;config[1]=source->uid_len==4?0:1;memcpy(config+2,password,4);
    config[6]=classic?2:3;config[24]=source->atqa;config[25]=source->atqa>>8;
    config[26]=source->sak;config[28]=source->blocks-1;config[29]=1;
    int type=ul_type(source);config[27]=classic?0:type==0?3:type==2?2:type==3 || type==4?0:1;
    unsigned config_page=type==3?16:type==4?37:type==5?41:type==6?131:type==7?227:0;
    bool metadata=!classic && type>=3;
    unsigned extras=metadata?10:0;if(!classic && config_page)extras+=4;
    if(io->total)*io->total=source->blocks+extras+1;
    if(!gen4(io,password,0xc6,NULL,0,rx,sizeof rx,&got) || got!=target->config_size ||
       memcmp(rx,target->config,target->config_size))return false;
    for(unsigned n=1;n<=source->blocks;n++) {
        unsigned block=n==source->blocks?0:n;
        if(!gen4_write(io,password,block,data+block*(classic?16:4),classic?16:4))return false;
        verified(io);
    }
    if(metadata) {
        for(unsigned i=0;i<8;i++) {
            if(!gen4_write(io,password,0xf2+i,source->signature+4*i,4))return false;
            verified(io);
        }
        for(unsigned i=0;i<2;i++) {
            if(!gen4_write(io,password,0xfa+i,source->version+4*i,4))return false;
            verified(io);
        }
    }
    if(!classic && config_page) {
        /* Optional NTAG password/PACK slots reflect the captured config pages.
         * I2C multi-sector variants are excluded by the complete-source gate. */
        const uint8_t slots[]={0xe5,0xf0,0xe6,0xf1};
        for(unsigned i=0;i<4;i++) {
            const uint8_t *bytes=data+(config_page+(i<2?2:3))*4;
            if(!gen4_write(io,password,slots[i],bytes,4))return false;
            verified(io);
        }
    }
    if(!gen4(io,password,0xf0,config,sizeof config,rx,sizeof rx,&got) || got!=2 ||
       !gen4(io,password,0xc6,NULL,0,rx,sizeof rx,&got) || (got!=30 && got!=32) || memcmp(config,rx,30))return false;
    verified(io);return true;
}
