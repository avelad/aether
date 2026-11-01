#include "flipper_nfc_type4.h"
#include "flipper_nfc_file_i.h"
#include <furi.h>
#include <nfc/protocols/mf_desfire/mf_desfire_i.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_device_defs.h>
#include <stdio.h>
#include <stdlib.h>

#define PUBLIC_FILE_MAX 4096u
#define PUBLIC_TOTAL_MAX 12288u
#define NDEF_MAX 8192u
static bool stopped(const flipper_type4_io_t *io){return io->stop && *io->stop;}
static uint32_t le(const uint8_t *p,unsigned n){uint32_t v=0;for(unsigned i=0;i<n;i++)v|=(uint32_t)p[i]<<(8*i);return v;}
static uint32_t be(const uint8_t *p,unsigned n){uint32_t v=0;for(unsigned i=0;i<n;i++)v=(v<<8)|p[i];return v;}
static bool exchange(const flipper_type4_io_t *io,const uint8_t *tx,size_t size,uint8_t *rx,size_t cap,size_t *got){
    *got=0;return !stopped(io) && io->exchange(io->context,tx,size,rx,cap,got) && *got<=cap;
}
/* Native DESFire responses put status first; AF is continuation, never an
 * invitation to append beyond the caller's buffer or loop without a bound. */
static int native(const flipper_type4_io_t *io,const uint8_t *tx,size_t size,uint8_t *out,size_t cap,size_t *got){
    uint8_t rx[513],more=0xaf;size_t n=0,total=0;
    for(unsigned frame=0;frame<256;frame++){
        if(!exchange(io,tx,size,rx,sizeof rx,&n) || !n)return -1;
        if(rx[0]!=0 && rx[0]!=0xaf)return rx[0];
        if(n-1>cap-total)return -1;
        if(n>1)memcpy(out+total,rx+1,n-1);
        total+=n-1;
        if(!rx[0]){*got=total;return 0;}
        tx=&more;size=1;
    }
    return -1;
}
static int command(const flipper_type4_io_t *io,uint8_t cmd,uint8_t *out,size_t cap,size_t *n){
    return native(io,&cmd,1,out,cap,n);
}
static bool protected_status(int status){return status==0x9d || status==0xae;}
static bool key_settings(const uint8_t *b,size_t n,MfDesfireKeySettings *s){
    if(n!=2 || (b[1]&15)>14)return false;
    s->is_master_key_changeable=b[0]&1;s->is_free_directory_list=b[0]&2;
    s->is_free_create_delete=b[0]&4;s->is_config_changeable=b[0]&8;
    s->change_key_id=b[0]>>4;s->max_keys=b[1]&15;s->flags=b[1]>>4;return true;
}
static bool key_versions(const flipper_type4_io_t *io,const MfDesfireKeySettings *s,SimpleArray *array){
    if(s->max_keys)simple_array_init(array,s->max_keys);
    for(unsigned i=0;i<s->max_keys;i++){
        uint8_t tx[]={0x64,i},rx[1];size_t n=0;
        if(native(io,tx,sizeof tx,rx,sizeof rx,&n) || n!=1)return false;
        *(MfDesfireKeyVersion *)simple_array_get(array,i)=rx[0];
    }
    return true;
}
static bool settings(const uint8_t *b,size_t n,MfDesfireFileSettings *s){
    if(n<4 || b[0]>5)return false;
    memset(s,0,sizeof *s);s->type=b[0];s->comm=b[1]&3;s->access_rights[0]=le(b+2,2);s->access_rights_len=1;
    size_t used=4;
    if(s->type<=MfDesfireFileTypeBackup){if(n<7)return false;s->data.size=le(b+4,3);used=7;}
    else if(s->type==MfDesfireFileTypeValue){
        if(n<17)return false;
        s->value.lo_limit=le(b+4,4);s->value.hi_limit=le(b+8,4);s->value.limited_credit_value=le(b+12,4);
        s->value.limited_credit_enabled=b[16]!=0;used=17;
    }else if(s->type==MfDesfireFileTypeLinearRecord || s->type==MfDesfireFileTypeCyclicRecord){
        if(n<13)return false;
        s->record.size=le(b+4,3);s->record.max=le(b+7,3);s->record.cur=le(b+10,3);used=13;
        if(s->record.cur>s->record.max)return false;
    }else{
        if(n<6)return false;
        s->transaction_mac.key_option=b[4];s->transaction_mac.key_version=b[5];used=6;
        if(b[1]&0x20){unsigned bytes=(b[4]&2)?4:2;if(n<used+bytes)return false;s->transaction_mac.counter_limit=be(b+used,bytes);used+=bytes;}
    }
    if(b[1]&0x80){
        if(n<=used)return false;
        unsigned extra=b[used++];if(extra>13 || n!=used+2*extra)return false;
        for(unsigned i=0;i<extra;i++)s->access_rights[s->access_rights_len++]=le(b+used+2*i,2);
        used+=2*extra;
    }
    return n==used;
}
static bool public_read(const MfDesfireFileSettings *s){
    if(s->comm!=MfDesfireFileCommunicationSettingsPlaintext)return false;
    for(unsigned i=0;i<s->access_rights_len;i++)
        if((s->access_rights[i]>>12)==14 || ((s->access_rights[i]>>4)&15)==14)return true;
    return false;
}
static bool read_file(const flipper_type4_io_t *io,uint8_t id,const MfDesfireFileSettings *s,MfDesfireFileData *file,size_t *total){
    if(!public_read(s) || s->type==MfDesfireFileTypeTransactionMac)return false;
    uint32_t size=s->type<=1?s->data.size:s->type==2?4:s->record.size;
    if(s->type==3 || s->type==4){if(s->record.cur && size>PUBLIC_FILE_MAX/s->record.cur)return false;size*=s->record.cur;}
    if(size>PUBLIC_FILE_MAX || size>PUBLIC_TOTAL_MAX-*total)return false;
    if(!size)return true;
    simple_array_init(file->data,size);uint8_t *bytes=simple_array_get_data(file->data);size_t offset=0;
    while(offset<size){
        uint8_t tx[8]={s->type<=1?0xbd:s->type==2?0x6c:0xbb,id};
        size_t take=size-offset;if(take>512 && s->type<=1)take=512;
        uint32_t wire_offset=s->type<=1?(uint32_t)offset:0;
        uint32_t wire_size=s->type<=1?(uint32_t)take:s->type==2?0:s->record.cur;
        for(unsigned i=0;i<3;i++){tx[2+i]=wire_offset>>(8*i);tx[5+i]=wire_size>>(8*i);}
        size_t n=0;int result=native(io,tx,s->type==2?2:8,bytes+offset,size-offset,&n);
        if(result || n!=take){simple_array_reset(file->data);return false;}
        offset+=n;
    }
    *total+=size;return true;
}
static bool read_desfire(const flipper_type4_io_t *io,MfDesfireData *data,bool *partial){
    uint8_t rx[512];size_t n=0,total=0;
    int status=command(io,0x6e,rx,sizeof rx,&n);
    if(!status && n==3){data->free_memory.is_present=true;data->free_memory.bytes_free=le(rx,3);}
    status=command(io,0x45,rx,sizeof rx,&n);
    if(protected_status(status)){data->master_key_settings.is_free_directory_list=false;*partial=true;return true;}
    if(status || !key_settings(rx,n,&data->master_key_settings) || !key_versions(io,&data->master_key_settings,data->master_key_versions))return false;
    status=command(io,0x6a,rx,sizeof rx,&n);
    if(protected_status(status)){data->master_key_settings.is_free_directory_list=false;*partial=true;return true;}
    if(status || n%3 || n/3>32)return false;
    size_t apps=n/3;
    if(apps){simple_array_init(data->application_ids,apps);memcpy(simple_array_get_data(data->application_ids),rx,n);simple_array_init(data->applications,apps);}
    for(unsigned a=0;a<apps;a++){
        if(io->progress)*io->progress=10+80*a/apps;
        uint8_t select[4]={0x5a};memcpy(select+1,simple_array_cget(data->application_ids,a),3);
        if(native(io,select,sizeof select,rx,sizeof rx,&n))return false;
        MfDesfireApplication *app=simple_array_get(data->applications,a);
        status=command(io,0x45,rx,sizeof rx,&n);
        if(protected_status(status)){*partial=true;continue;}
        if(status || !key_settings(rx,n,&app->key_settings) || !key_versions(io,&app->key_settings,app->key_versions))return false;
        status=command(io,0x6f,rx,sizeof rx,&n);
        if(protected_status(status)){app->key_settings.is_free_directory_list=false;*partial=true;continue;}
        if(status || n>32)return false;
        unsigned files=n;
        if(!files)continue;
        simple_array_init(app->file_ids,files);memcpy(simple_array_get_data(app->file_ids),rx,n);
        simple_array_init(app->file_settings,files);simple_array_init(app->file_data,files);
        for(unsigned f=0;f<files;f++){
            uint8_t id=*(const MfDesfireFileId *)simple_array_cget(app->file_ids,f),tx[]={0xf5,id};
            MfDesfireFileSettings *s=simple_array_get(app->file_settings,f);
            status=native(io,tx,sizeof tx,rx,sizeof rx,&n);
            if(status || !settings(rx,n,s))return false;
            if(!read_file(io,id,s,simple_array_get(app->file_data,f),&total))*partial=true;
            if(stopped(io))return false;
        }
    }
    return true;
}
/* ISO 7816 response chaining and one corrected-Le retry. */
static bool apdu(const flipper_type4_io_t *io,const uint8_t *cmd,size_t size,uint8_t *out,size_t cap,size_t *got){
    if(size>32)return false;
    uint8_t tx[32],rx[514];memcpy(tx,cmd,size);size_t tx_size=size,total=0;bool corrected=false;
    for(unsigned round=0;round<32;round++){
        size_t n=0;if(!exchange(io,tx,tx_size,rx,sizeof rx,&n) || n<2)return false;
        uint8_t sw1=rx[n-2],sw2=rx[n-1];
        if(sw1==0x6c && !corrected && tx_size>=5){tx[tx_size-1]=sw2;corrected=true;continue;}
        if(n-2>cap-total)return false;
        if(n>2)memcpy(out+total,rx,n-2);
        total+=n-2;
        if(sw1==0x90 && !sw2){*got=total;return true;}
        if(sw1!=0x61)return false;
        const uint8_t get[]={0,0xc0,0,0,sw2};memcpy(tx,get,sizeof get);tx_size=sizeof get;corrected=false;
    }
    return false;
}
static bool binary(const flipper_type4_io_t *io,unsigned offset,uint8_t *out,size_t size,unsigned chunk){
    while(size){
        unsigned take=size<chunk?size:chunk;if(!take || take>255 || offset>0x7fff)return false;
        const uint8_t cmd[]={0,0xb0,offset>>8,offset,take};size_t n=0;
        if(!apdu(io,cmd,sizeof cmd,out,take,&n) || n!=take)return false;
        out+=take;size-=take;offset+=take;
    }
    return true;
}
static bool read_ndef(const flipper_type4_io_t *io,uint8_t **bytes,size_t *size,uint8_t id[2]){
    const uint8_t select_app[]={0,0xa4,4,0,7,0xd2,0x76,0,0,0x85,1,1,0};
    const uint8_t select_cc[]={0,0xa4,0,0x0c,2,0xe1,3};uint8_t rx[512];size_t n=0;
    if(!apdu(io,select_app,sizeof select_app,rx,sizeof rx,&n) || !apdu(io,select_cc,sizeof select_cc,rx,sizeof rx,&n))return false;
    if(!binary(io,0,rx,7,7))return false;
    unsigned cc=be(rx,2),chunk=be(rx+3,2);
    if(cc<7 || cc>sizeof rx || (rx[2]>>4)<2 || (rx[2]>>4)>3 || !chunk)return false;
    if(chunk>255)chunk=255;
    if(cc>7 && !binary(io,7,rx+7,cc-7,chunk))return false;
    unsigned max_size=0,nlen=2;bool found=false;
    for(unsigned p=7;p<cc;){
        unsigned type=rx[p++];if(type==0)continue;if(type==0xfe)break;
        if(p>=cc)return false;
        unsigned len=rx[p++];if(len>cc-p)return false;
        if((type==4 && len==6) || (type==6 && len==8)){
            nlen=type==4?2:4;
            if(rx[p+2+nlen]==0){memcpy(id,rx+p,2);max_size=be(rx+p+2,nlen);found=true;break;}
        }
        p+=len;
    }
    if(!found || max_size<nlen)return false;
    const uint8_t select_file[]={0,0xa4,0,0x0c,2,id[0],id[1]};
    if(!apdu(io,select_file,sizeof select_file,rx,sizeof rx,&n) || !binary(io,0,rx,nlen,chunk))return false;
    size_t length=be(rx,nlen);if(length>NDEF_MAX || length>max_size-nlen)return false;
    uint8_t *data=malloc(length?length:1);if(!data)return false;
    if(!binary(io,nlen,data,length,chunk)){free(data);return false;}
    *bytes=data;*size=length;return true;
}
bool flipper_type4_read(const flipper_type4_io_t *io,const void *iso_data,board_nfc_tag_t *tag,
                        uint8_t *document,size_t cap,size_t *size){
    if(!io || !io->exchange || !iso_data || !tag || !document || !size)return false;
    uint8_t version[28];size_t n=0;uint8_t *text=NULL;size_t text_size=0;bool ok=false,partial=false;
    int status=command(io,0x60,version,sizeof version,&n);
    if(!status && n==28 && version[0]==4 && version[1]==1){
        MfDesfireData *data=mf_desfire_alloc();iso14443_4a_copy(data->iso14443_4a_data,iso_data);
        memcpy(&data->version,version,sizeof version);
        ok=read_desfire(io,data,&partial) && flipper_nfc_file_pack(&nfc_device_mf_desfire,data,&text,&text_size);
        mf_desfire_free(data);
    }else if(!stopped(io)){
        uint8_t *ndef=NULL,id[2];size_t length=0;
        ok=read_ndef(io,&ndef,&length,id) && flipper_nfc_file_pack(&nfc_device_iso14443_4a,iso_data,&text,&text_size);
        if(ok){
            size_t extra=length*3+128;uint8_t *grown=realloc(text,text_size+extra);
            if(!grown)ok=false;
            else{
                text=grown;size_t at=text_size;
                at+=(size_t)snprintf((char *)text+at,extra,"NDEF file ID: %02X %02X\nNDEF length: %u\n",id[0],id[1],(unsigned)length);
                if(length){memcpy(text+at,"NDEF data:",10);at+=10;for(size_t i=0;i<length;i++)at+=(size_t)snprintf((char *)text+at,4," %02X",ndef[i]);text[at++]='\n';}
                text_size=at;
            }
        }
        free(ndef);
    }
    if(ok && partial){
        const char marker[]="Aether incomplete: true\n";uint8_t *grown=realloc(text,text_size+sizeof marker);
        if(!grown)ok=false;else{text=grown;memcpy(text+text_size,marker,sizeof marker-1);text_size+=sizeof marker-1;}
    }
    if(ok)ok=!stopped(io) && text_size<=cap && flipper_nfc_file_decode(text,text_size,tag,document,cap,size);
    free(text);if(ok && io->progress)*io->progress=100;return ok;
}
