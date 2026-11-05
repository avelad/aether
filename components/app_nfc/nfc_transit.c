#include "nfc_transit.h"
#include "cal_dates.h"
#include "flipper_nfc_file.h"
#include "nfc_memory.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* Record layouts follow Flipper's Bip!, Troika (mosgortrans), Opal and ITSO
 * supported-card parsers. Decode wire bytes explicitly and use the capture's
 * validity maps before interpreting them. */
const char *nfc_transit_name(nfc_transit_profile_t profile)
{
    static const char *const names[]={NULL,"Bip!","Troika","Opal","ITSO"};
    return (unsigned)profile<sizeof names/sizeof names[0]?names[profile]:NULL;
}

static uint32_t bits(const uint8_t *p, unsigned start, unsigned count, bool little)
{
    uint32_t value=0;
    for(unsigned i=0;i<count;i++) {
        unsigned bit=start+i;
        unsigned in_byte=bit%8;
        value |= ((p[bit/8]>>(little?in_byte:7-in_byte))&1u)<<(little?i:count-1-i);
    }
    return value;
}

static bool date_valid(nfc_transit_date_t d)
{
    return d.year && d.month>=1 && d.month<=12 && d.day>=1 &&
           d.day<=cal_days_in_month(d.year,d.month) && d.hour<24 && d.minute<60 && d.second<60;
}

static nfc_transit_date_t epoch_date(unsigned year,unsigned days)
{
    while(days>=(unsigned)cal_days_in_year(year))days-=cal_days_in_year(year++);
    unsigned month=1;
    while(days>=(unsigned)cal_days_in_month(year,month))days-=cal_days_in_month(year,month++);
    return (nfc_transit_date_t){.year=year,.month=month,.day=days+1};
}

static void add(nfc_transit_t *out,nfc_transit_section_t section,nfc_transit_field_t field,
                int32_t number,nfc_transit_date_t date)
{
    if(out->count<sizeof out->rows/sizeof out->rows[0])
        out->rows[out->count++]=(nfc_transit_row_t){field,section,number,date};
}

static void add_number(nfc_transit_t *out,nfc_transit_section_t section,nfc_transit_field_t field,int32_t number)
{
    add(out,section,field,number,(nfc_transit_date_t){0});
}

static const uint8_t *classic_block(const board_nfc_tag_t *tag,const uint8_t *dump,unsigned block)
{
    return block<tag->blocks && nfc_classic_valid(tag->valid_blocks,block)?dump+16u*block:NULL;
}

static bool has_key(const board_nfc_tag_t *tag,const uint8_t *dump,unsigned sector,
                    bool key_b,const uint8_t key[6])
{
    const uint64_t mask=key_b?tag->key_b_mask:tag->key_a_mask;
    return ((mask>>sector)&1u) && !memcmp(dump+16u*(sector*4+3)+(key_b?10:0),key,6);
}

static nfc_transit_date_t bip_date(const uint8_t *block)
{
    return (nfc_transit_date_t){
        .year=2000+bits(block,15,5,true),.month=bits(block,11,4,true),
        .day=bits(block,6,5,true),.hour=bits(block,20,5,true),
        .minute=bits(block,25,6,true),.second=bits(block,31,6,true),.timed=true,
    };
}

static uint32_t date_order(nfc_transit_date_t d)
{
    return (((d.year-2000)*12u+d.month)*31u+d.day)*86400u+
           d.hour*3600u+d.minute*60u+d.second;
}

static void bip_history(nfc_transit_t *out,const board_nfc_tag_t *tag,const uint8_t *dump,
                        unsigned first,nfc_transit_field_t field,unsigned amount_offset)
{
    unsigned begin=out->count;
    for(unsigned i=0;i<3;i++) {
        const uint8_t *block=classic_block(tag,dump,first+i);
        if(!block)continue;
        nfc_transit_date_t date=bip_date(block);
        if(date_valid(date))add(out,TRANSIT_MAIN,field,bits(block+amount_offset,2,14,true),date);
    }
    for(unsigned i=begin+1;i<out->count;i++) {
        nfc_transit_row_t entry=out->rows[i];
        unsigned j=i;
        while(j>begin && date_order(entry.date)>date_order(out->rows[j-1].date)) {
            out->rows[j]=out->rows[j-1];
            --j;
        }
        out->rows[j]=entry;
    }
}

static bool bip_balance(const uint8_t *block,int32_t *balance)
{
    if(!block)return false;
    uint32_t value=bits(block,0,32,true);
    if((value^bits(block+4,0,32,true))!=UINT32_MAX || value!=bits(block+8,0,32,true) ||
       block[12]!=block[14] || block[13]!=block[15] || (block[12]^block[13])!=0xff)return false;
    /* Bip! stores the magnitude in the low word. Bit 30 marks a negative
     * balance (Universidad de Chile, study of Bip! security, figure 5.4). */
    int32_t magnitude=value&0xffff;
    *balance=(value&UINT32_C(0x40000000))?-magnitude:magnitude;
    return true;
}

static bool parse_bip(nfc_transit_t *out,const board_nfc_tag_t *tag,const uint8_t *dump)
{
    const uint8_t key_a[]={0x3a,0x42,0xf3,0x3a,0xf4,0x29};
    const uint8_t key_b[]={0x1f,0xc2,0x35,0xac,0x13,0x09};
    if(tag->blocks!=64 || !has_key(tag,dump,0,false,key_a) || !has_key(tag,dump,0,true,key_b))return false;
    const uint8_t *id=classic_block(tag,dump,1);
    if(id && bits(id,32,32,true))
        snprintf(out->card_number,sizeof out->card_number,"%" PRIu32,bits(id,32,32,true));
    int32_t primary=0,backup=0;
    bool first=bip_balance(classic_block(tag,dump,33),&primary);
    bool second=bip_balance(classic_block(tag,dump,34),&backup);
    if((first || second) && (!first || !second || primary==backup))
        add_number(out,TRANSIT_MAIN,TRANSIT_BALANCE,first?primary:backup);
    const uint8_t *window=classic_block(tag,dump,21);
    if(window) {
        nfc_transit_date_t date=bip_date(window);
        if(date_valid(date))add(out,TRANSIT_MAIN,TRANSIT_TRANSFER_END,0,date);
    }
    bip_history(out,tag,dump,40,TRANSIT_TOP_UP,9);
    bip_history(out,tag,dump,44,TRANSIT_FARE,10);
    return out->count || out->card_number[0];
}

typedef struct {uint8_t offset,width;} field_bits_t;
typedef enum { ABSOLUTE_DAYS, DURATION_DAYS, DURATION_MINUTES, MINUTE_BASE } validity_t;
typedef struct {
    uint16_t id,epoch;
    field_bits_t use_before, from, end, journeys, balance, activation;
    validity_t validity;
    bool journeys_used, whole_rubles;
} ticket_layout_t;

/* All offsets are MSB-first, relative to the two consecutive data blocks.
 * E4's activation flag selects its day-based validity window. */
static const ticket_layout_t tickets[]={
    {.id=2,.epoch=1992,.use_before={56,16},.from={157,16},.end={173,16},.journeys={221,16},.journeys_used=true},
    {.id=6,.epoch=1992,.use_before={56,16},.from={157,16},.end={173,16},.journeys={197,10}},
    {.id=8,.epoch=1992,.from={128,16},.end={144,8},.journeys={168,8},.validity=DURATION_DAYS},
    {.id=0xa,.epoch=2016,.from={64,12},.end={76,19},.journeys={128,8},.validity=DURATION_MINUTES},
    {.id=0xc,.epoch=1992,.use_before={56,16},.from={128,16},.end={144,8},.journeys={166,10},.validity=DURATION_DAYS},
    {.id=0xd,.epoch=1992,.use_before={64,16},.from={128,16},.end={144,8},.journeys={166,10},.validity=DURATION_DAYS},
    {.id=0x1c1,.epoch=1992,.use_before={61,16},.balance={196,19}},
    {.id=0x1c2,.epoch=1992,.use_before={71,16},.from={97,16},.end={131,20},.journeys={167,10},
     .activation={113,9},.validity=DURATION_MINUTES},
    {.id=0x1c3,.epoch=1992,.use_before={61,16},.balance={188,22},.whole_rubles=true},
    {.id=0x1c4,.epoch=2016,.use_before={71,13},.from={94,13},.end={128,20},
     .activation={107,9},.validity=DURATION_MINUTES},
    {.id=0x1c5,.epoch=2019,.use_before={61,13},.balance={167,19}},
    {.id=0x1c6,.epoch=2019,.use_before={71,13},.from={94,23},.end={128,20},
     .journeys={182,7},.validity=MINUTE_BASE},
    {.id=0x3ccb,.epoch=1992,.from={66,16},.end={82,16}},
};

static void troika_ticket(nfc_transit_t *out,nfc_transit_section_t section,const uint8_t *p)
{
    unsigned department=bits(p,0,10,false);
    if(department!=0x106 && department!=0x108 && department!=0x10a &&
       department!=0x10e && department!=0x110 && department!=0x117)return;
    unsigned id=bits(p,52,4,false);
    if(id>=0xe)id=bits(p,52,id==0xe?9:14,false);
    const ticket_layout_t *layout=NULL;
    for(unsigned i=0;i<sizeof tickets/sizeof tickets[0];i++)
        if(tickets[i].id==id){layout=&tickets[i];break;}
    if(!layout || !bits(p,20,32,false))return;
    unsigned before=bits(p,layout->use_before.offset,layout->use_before.width,false);
    unsigned from=bits(p,layout->from.offset,layout->from.width,false);
    unsigned end=bits(p,layout->end.offset,layout->end.width,false);
    unsigned activation=bits(p,layout->activation.offset,layout->activation.width,false);
    if(id==0x1c4 && !bits(p,0xd7,1,false))activation=0;
    if(id==2 && (!from || !end))return;
    if(layout->balance.width) {
        int32_t funds=bits(p,layout->balance.offset,layout->balance.width,false);
        add_number(out,section,TRANSIT_BALANCE,layout->whole_rubles?funds*100:funds);
    }
    if(layout->journeys.width)
        add_number(out,section,layout->journeys_used?TRANSIT_TRIPS_USED:TRANSIT_TRIPS_LEFT,
                   bits(p,layout->journeys.offset,layout->journeys.width,false));
    if(from) {
        unsigned from_days=layout->validity==MINUTE_BASE?from/1440:from;
        add(out,section,TRANSIT_VALID_FROM,0,epoch_date(layout->epoch,from_days));
        if(activation || end) {
            unsigned last=end;
            if(activation)last=from+activation;
            else if(layout->validity==DURATION_DAYS)last=from+end;
            else if(layout->validity==DURATION_MINUTES)last=from+(end-1)/1440;
            else if(layout->validity==MINUTE_BASE)last=(from+end-1)/1440;
            if(last>=from_days)add(out,section,TRANSIT_VALID_TO,0,epoch_date(layout->epoch,last));
        }
    }
    if(before)add(out,section,TRANSIT_USE_BEFORE,0,epoch_date(layout->epoch,before));
}

static void parse_troika(nfc_transit_t *out,const board_nfc_tag_t *tag,const uint8_t *dump)
{
    const uint8_t key_1k[]={0x08,0xb3,0x86,0x46,0x32,0x29};
    const uint8_t key_4k[]={0xa7,0x3f,0x5d,0xc1,0xd3,0x33};
    if(!has_key(tag,dump,tag->blocks==64?11:8,false,tag->blocks==64?key_1k:key_4k))return;
    const unsigned starts[]={32,28,16};
    for(unsigned i=0;i<3;i++) {
        unsigned start=starts[i];
        const uint8_t *p=classic_block(tag,dump,start);
        if(p && classic_block(tag,dump,start+1))troika_ticket(out,TRANSIT_METRO+i,p);
    }
    if(out->count)out->profile=TRANSIT_TROIKA;
}

static bool parse_desfire(const flipper_nfc_content_t *file,void *context)
{
    nfc_transit_t *out=context;
    const uint8_t opal_aid[]={0x31,0x45,0x53},itso_aid[]={0x16,0x02,0xa0};
    const uint8_t *p=file->data;
    if(!file->standard || !file->readable || file->offset)return true;
    if(file->file==7 && file->declared==16 && file->length==16 && !memcmp(file->application,opal_aid,3)) {
        unsigned minutes=bits(p,89,11,true);
        if(bits(p,32,4,true)>9 || minutes>=1440 || !bits(p,0,32,true))return true;
        int32_t cents=bits(p,53,21,true);
        if(cents>=0x100000)cents-=0x200000;
        out->profile=TRANSIT_OPAL;
        add_number(out,TRANSIT_MAIN,TRANSIT_BALANCE,cents);
        add_number(out,TRANSIT_MAIN,TRANSIT_WEEKLY,bits(p,108,4,true));
        unsigned days=bits(p,74,15,true);
        if(days || minutes) {
            nfc_transit_date_t date=epoch_date(1980,days);
            date.hour=minutes/60;date.minute=minutes%60;date.timed=true;
            add(out,TRANSIT_MAIN,TRANSIT_LAST_TRANSACTION,0,date);
        }
        return false;
    }
    if(file->file==15 && file->declared>=32 && file->length>=32 && !memcmp(file->application,itso_aid,3)) {
        const uint8_t prefix[]={0x63,0x35,0x97};
        if(memcmp(p+2,prefix,sizeof prefix))return true;
        for(unsigned i=0;i<18;i++) {
            unsigned digit=bits(p,16+i*4,4,false);
            if(digit>9){out->card_number[0]=0;return true;}
            out->card_number[i]='0'+digit;
        }
        out->card_number[18]=0;
        out->profile=TRANSIT_ITSO;
        unsigned days=bits(p,112,16,false);
        if(days && days!=0xffff)add(out,TRANSIT_MAIN,TRANSIT_EXPIRY,0,epoch_date(1997,days));
        return false;
    }
    return true;
}

void nfc_transit_parse(const board_nfc_tag_t *tag,const uint8_t *dump,size_t size,nfc_transit_t *out)
{
    memset(out,0,sizeof *out);
    if(!tag || !dump || !size || tag->kind!=BOARD_NFC_A)return;
    if(tag->type==BOARD_NFC_T_DESFIRE) {
        flipper_nfc_file_content_each(dump,size,parse_desfire,out);
    } else if(tag->type==BOARD_NFC_T_CLASSIC && (tag->blocks==64 || tag->blocks==256) &&
              size==(size_t)tag->blocks*16) {
        if(parse_bip(out,tag,dump))out->profile=TRANSIT_BIP;
        else parse_troika(out,tag,dump);
    }
}
