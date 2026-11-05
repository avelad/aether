#include "nfc_file.h"
#include "nfc_memory.h"
#include "nfc_transit.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t dump[NFC_DUMP_MAX];

static void check_date(nfc_transit_date_t d,unsigned year,unsigned month,unsigned day)
{
    assert(d.year==year && d.month==month && d.day==day);
}

int main(int argc,char **argv)
{
    assert(argc==7);
    board_nfc_tag_t tag;
    size_t size;
    nfc_transit_t result;
    assert(nfc_file_load(argv[1],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_BIP && !strcmp(result.card_number,"123456789"));
    assert(result.count==5 && result.rows[0].field==TRANSIT_BALANCE && result.rows[0].number==12345);
    assert(result.rows[1].field==TRANSIT_TRANSFER_END && result.rows[1].date.second==45);
    assert(result.rows[2].field==TRANSIT_TOP_UP && result.rows[2].number==2000);
    assert(result.rows[3].field==TRANSIT_FARE && result.rows[3].number==830 && result.rows[3].date.hour==9);
    assert(result.rows[4].field==TRANSIT_FARE && result.rows[4].number==800);
    /* Negative sample from the Bip! study, figure 5.4. */
    const uint8_t debit[]={0x6e,0,0,0xc0,0x91,0xff,0xff,0x3f,0x6e,0,0,0xc0,0x31,0xce,0x31,0xce};
    memcpy(dump+33*16,debit,sizeof debit);
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.rows[0].field==TRANSIT_BALANCE && result.rows[0].number==-110);
    dump[33*16+8]^=1;
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.rows[0].field==TRANSIT_TRANSFER_END);
    tag.valid_blocks[0]&=~(UINT64_C(1)<<33);
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_BIP && result.count==4 && result.rows[0].field==TRANSIT_TRANSFER_END);
    tag.key_b_mask=0;
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_NONE && !result.count);

    assert(nfc_file_load(argv[2],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_TROIKA && result.count==6);
    assert(result.rows[0].section==TRANSIT_METRO && result.rows[0].field==TRANSIT_BALANCE &&
           result.rows[0].number==4321);
    assert(result.rows[2].section==TRANSIT_EDINY && result.rows[2].field==TRANSIT_TRIPS_LEFT &&
           result.rows[2].number==7);
    check_date(result.rows[3].date,2024,2,29);
    check_date(result.rows[4].date,2024,3,1);
    tag.valid_blocks[0]&=~(UINT64_C(1)<<33);
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.count==4 && result.rows[0].section==TRANSIT_EDINY);
    const uint8_t troika_4k_key[]={0xa7,0x3f,0x5d,0xc1,0xd3,0x33};
    memcpy(dump+16*35,troika_4k_key,sizeof troika_4k_key);
    tag.blocks=256;tag.key_a_mask=UINT64_C(1)<<8;
    nfc_transit_parse(&tag,dump,4096,&result);
    assert(result.profile==TRANSIT_TROIKA && result.count==4);

    assert(nfc_file_load(argv[3],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_OPAL && result.count==3 && result.rows[0].number==-52);
    assert(result.rows[1].field==TRANSIT_WEEKLY && result.rows[1].number==4);
    assert(result.rows[2].field==TRANSIT_LAST_TRANSACTION && result.rows[2].date.hour==8 &&
           result.rows[2].date.minute==12);
    check_date(result.rows[2].date,2024,2,29);

    assert(nfc_file_load(argv[4],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_ITSO && result.count==1 && !strcmp(result.card_number,"633597123456789012"));
    assert(result.rows[0].field==TRANSIT_EXPIRY);
    check_date(result.rows[0].date,2032,2,29);
    /* The public file is absent in the truncated native capture. */
    nfc_transit_parse(&tag,dump,10,&result);
    assert(result.profile==TRANSIT_NONE && !result.count && !result.card_number[0]);
    for(int i=5;i<argc;i++) {
        assert(nfc_file_load(argv[i],&tag,dump,sizeof dump,&size));
        nfc_transit_parse(&tag,dump,size,&result);
        assert(result.profile==TRANSIT_NONE && !result.count);
    }

    puts("Transit: Bip!, Troika 1K/4K, Opal and ITSO native vectors passed");
    return 0;
}
