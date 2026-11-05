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
    assert(argc==22);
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
    for(int i=7;i<=8;i++) {
        assert(nfc_file_load(argv[i],&tag,dump,sizeof dump,&size));
        nfc_transit_parse(&tag,dump,size,&result);
        assert(result.profile==TRANSIT_NONE && !result.count);
    }

    assert(nfc_file_load(argv[5],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_CLIPPER && result.count==4 && !strcmp(result.card_number,"4123456789"));
    assert(result.rows[0].field==TRANSIT_BALANCE && result.rows[0].number==-52);
    assert(result.rows[1].field==TRANSIT_LAST_TRANSACTION && result.rows[1].date.hour==16 &&
           result.rows[1].date.minute==22);
    check_date(result.rows[1].date,2024,2,29);
    assert(result.rows[2].field==TRANSIT_FARE && result.rows[2].number==530 && result.rows[2].agency==4);
    assert(result.rows[3].field==TRANSIT_FARE && result.rows[3].number==-25 && result.rows[3].agency==18 &&
           result.rows[3].date.hour==13 && result.rows[3].date.minute==8);
    assert(nfc_file_load(argv[9],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_CLIPPER && !result.count && !strcmp(result.card_number,"4123456789"));
    assert(nfc_file_load(argv[10],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_CLIPPER && result.count==18 && result.rows[17].number==-25);

    assert(nfc_file_load(argv[6],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_PODOROZHNIK && result.count==5);
    assert(result.rows[0].field==TRANSIT_BALANCE && result.rows[0].number==64321);
    assert(result.rows[1].field==TRANSIT_TRIPS_USED && result.rows[1].number==11);
    assert(result.rows[2].field==TRANSIT_LAST_RIDE && result.rows[2].date.hour==8 &&
           result.rows[2].date.minute==12);
    check_date(result.rows[2].date,2024,2,29);
    assert(result.rows[3].field==TRANSIT_FARE && result.rows[3].number==6700);
    assert(result.rows[4].field==TRANSIT_TOP_UP && result.rows[4].number==125050 &&
           result.rows[4].date.hour==18 && result.rows[4].date.minute==15);
    check_date(result.rows[4].date,2024,2,28);
    tag.valid_blocks[0]&=~(UINT64_C(1)<<21);
    tag.blocks=256;
    nfc_transit_parse(&tag,dump,4096,&result);
    assert(result.profile==TRANSIT_PODOROZHNIK && result.count==2);
    tag.key_a_mask=0;
    nfc_transit_parse(&tag,dump,4096,&result);
    assert(result.profile==TRANSIT_NONE && !result.count);

    assert(nfc_file_load(argv[11],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_MYKI && !result.count && !strcmp(result.card_number,"308425246801359"));

    assert(nfc_file_load(argv[12],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_TIANJIN && result.count==2 && result.rows[0].number==620);
    assert(result.rows[1].field==TRANSIT_SALE_DATE && result.rows[1].date.hour==17 && result.rows[1].date.minute==43);
    check_date(result.rows[1].date,2024,2,29);
    nfc_transit_parse(&tag,dump,14*4,&result);
    assert(result.profile==TRANSIT_NONE);
    memcpy(dump+11*4,dump+13*4,8);
    nfc_transit_parse(&tag,dump,13*4,&result);
    assert(result.profile==TRANSIT_TIANJIN);
    dump[11*4+1]^=1;
    nfc_transit_parse(&tag,dump,13*4,&result);
    assert(result.profile==TRANSIT_NONE);

    assert(nfc_file_load(argv[13],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_MOSCOW_SOCIAL && !strcmp(result.card_number,"9643907712345678900"));
    assert(result.count==7 && result.rows[0].field==TRANSIT_EXPIRY);
    check_date(result.rows[0].date,2028,12,0);
    assert(result.rows[1].section==TRANSIT_METRO && result.rows[1].number==4321);
    assert(result.rows[3].section==TRANSIT_GROUND && result.rows[3].number==7);
    tag.valid_blocks[0]&=~(UINT64_C(1)<<17);
    tag.blocks=256;
    nfc_transit_parse(&tag,dump,4096,&result);
    assert(result.profile==TRANSIT_MOSCOW_SOCIAL && result.count==3);
    dump[60*16+10]^=0x10;
    nfc_transit_parse(&tag,dump,4096,&result);
    assert(result.profile==TRANSIT_NONE && !result.card_number[0]);

    assert(nfc_file_load(argv[14],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_ZARAGOZA_BUS && result.count==4 && !strcmp(result.card_number,"BE031234"));
    assert(result.rows[0].field==TRANSIT_BALANCE && result.rows[0].number==9235);
    assert(result.rows[1].field==TRANSIT_TOP_UP && result.rows[1].number==5000);
    assert(result.rows[2].field==TRANSIT_FARE && result.rows[2].number==550 && result.rows[2].date.hour==16);
    assert(result.rows[3].date.hour==15);
    check_date(result.rows[1].date,2026,2,14);
    dump[8*16]^=1;
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.rows[0].field==TRANSIT_BALANCE && result.rows[0].number==9235);
    tag.valid_blocks[0]&=~(UINT64_C(1)<<9);
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.count==3 && result.rows[0].field==TRANSIT_TOP_UP);
    dump[1*16+15]^=1;
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_NONE);

    assert(nfc_file_load(argv[15],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_LAZO && result.count==2 && !strcmp(result.card_number,"CT420137"));
    assert(result.rows[0].field==TRANSIT_BALANCE && result.rows[0].number==5000);
    assert(result.rows[1].field==TRANSIT_RIDE && result.rows[1].date.hour==22 && result.rows[1].date.minute==44);
    check_date(result.rows[1].date,2026,8,24);

    assert(nfc_file_load(argv[16],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_ZARAGOZA_BUS && result.count==5 && !strcmp(result.card_number,"BP876543"));
    assert(result.rows[0].field==TRANSIT_RIDE);
    assert(result.rows[1].section==TRANSIT_PASS_1 && result.rows[1].field==TRANSIT_VALID_FROM);
    check_date(result.rows[1].date,2026,2,15);
    check_date(result.rows[2].date,2026,3,16);
    assert(result.rows[3].section==TRANSIT_PASS_2);
    check_date(result.rows[4].date,2026,4,30);

    assert(nfc_file_load(argv[17],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_RENFE_VALENCIA && result.count==1);
    assert(result.rows[0].field==TRANSIT_TRIPS_LEFT && result.rows[0].number==7);
    dump[5*16+4]=0;
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.count==1 && result.rows[0].number==0);
    tag.valid_blocks[0]&=~(UINT64_C(1)<<5);
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_RENFE_VALENCIA && !result.count);
    tag.key_a_mask&=~(UINT64_C(1)<<2);
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_NONE);

    assert(nfc_file_load(argv[18],&tag,dump,sizeof dump,&size));
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_TMOBILITAT && !strcmp(result.card_number,"012345678DZ"));
    tag.ats[5]=0x04;tag.ats[6]=0x09; /* T-money has the same protocol. */
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_NONE);
    tag.ats[5]=0x2a;tag.ats[6]=0x26;
    tag.ats_len=tag.ats[0]=6;
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_NONE);

    assert(nfc_file_load(argv[19],&tag,dump,sizeof dump,&size));
    assert(tag.files==12 && !tag.files_read && tag.protected_content);
    nfc_transit_parse(&tag,dump,size,&result);
    assert(result.profile==TRANSIT_CRTM && !result.count);
    for(int i=20;i<argc;i++) {
        assert(nfc_file_load(argv[i],&tag,dump,sizeof dump,&size));
        nfc_transit_parse(&tag,dump,size,&result);
        assert(result.profile==TRANSIT_NONE);
    }
    puts("Transit: fourteen profiles with native vectors passed");
    return 0;
}
