#include "flipper_desfire_target.h"
#include "flipper_nfc_file_i.h"
#include <nfc/protocols/mf_desfire/mf_desfire_i.h>
#include <stdlib.h>
#include <string.h>

enum { DF_OK=0, DF_MORE=0xaf, DF_LENGTH=0x7e, DF_PERMISSION=0x9d,
       DF_COMMAND=0x1c, DF_APP_NOT_FOUND=0xa0, DF_FILE_NOT_FOUND=0xf0, DF_BOUNDARY=0xbe };

struct FlipperDesfireTarget {
    MfDesfireData *data;
    const MfDesfireApplication *app;
    const uint8_t *remaining;
    size_t remaining_size;
    uint8_t version_step;
    uint8_t command[64],reply[64],last[64];
    size_t command_size,reply_size,reply_at,last_size,frame_limit;
    uint8_t rx_sequence,tx_sequence;
};

static uint32_t read_le24(const uint8_t *bytes)
{
    return bytes[0]|(uint32_t)bytes[1]<<8|(uint32_t)bytes[2]<<16;
}

static void append_le(uint8_t **cursor,uint32_t value,unsigned length)
{
    for(unsigned i=0;i<length;i++)*(*cursor)++=(uint8_t)(value>>(i*8));
}

static bool plain_public(const MfDesfireFileSettings *file)
{
    if(file->comm)return false;
    for(unsigned i=0;i<file->access_rights_len;i++) {
        const uint16_t rights=file->access_rights[i];
        if((rights>>12)==14 || ((rights>>4)&15)==14)return true;
    }
    return false;
}

static uint8_t next_data(FlipperDesfireTarget *target,uint8_t *out,size_t *size)
{
    *size=target->remaining_size<48?target->remaining_size:48;
    if(*size) {
        memcpy(out,target->remaining,*size);
        target->remaining+=*size;
        target->remaining_size-=*size;
    }
    return target->remaining_size?DF_MORE:DF_OK;
}

static uint8_t version_frame(FlipperDesfireTarget *target,uint8_t *out,size_t *size)
{
    const uint8_t *version=(const uint8_t *)&target->data->version;
    unsigned part=target->version_step++;
    *size=part<2?7:14;
    memcpy(out,version+part*7,*size);
    if(part<2)return DF_MORE;
    target->version_step=0;
    return DF_OK;
}

static uint8_t key_settings(const MfDesfireKeySettings *settings,uint8_t *out,size_t *size)
{
    if(!settings->is_free_directory_list)return DF_PERMISSION;
    out[0]=(settings->change_key_id<<4)|(settings->is_config_changeable?8:0)|
        (settings->is_free_create_delete?4:0)|2|(settings->is_master_key_changeable?1:0);
    out[1]=(settings->flags<<4)|settings->max_keys;*size=2;
    return DF_OK;
}

static uint8_t file_settings(const MfDesfireFileSettings *file,uint8_t *out,size_t *size)
{
    uint8_t *cursor=out;
    if(file->type>MfDesfireFileTypeCyclicRecord ||
       !file->access_rights_len || file->access_rights_len>14)return DF_COMMAND;
    *cursor++=file->type;*cursor++=file->comm|(file->access_rights_len>1?0x80:0);
    append_le(&cursor,file->access_rights[0],2);
    if(file->type<=MfDesfireFileTypeBackup)append_le(&cursor,file->data.size,3);
    else if(file->type==MfDesfireFileTypeValue){
        append_le(&cursor,file->value.lo_limit,4);append_le(&cursor,file->value.hi_limit,4);
        append_le(&cursor,file->value.limited_credit_value,4);*cursor++=file->value.limited_credit_enabled;
    }else{
        append_le(&cursor,file->record.size,3);append_le(&cursor,file->record.max,3);
        append_le(&cursor,file->record.cur,3);
    }
    if(file->access_rights_len>1){
        *cursor++=file->access_rights_len-1;
        for(unsigned i=1;i<file->access_rights_len;i++)append_le(&cursor,file->access_rights[i],2);
    }
    *size=(size_t)(cursor-out);return DF_OK;
}

static uint8_t file_command(FlipperDesfireTarget *target,const uint8_t *cmd,size_t length,uint8_t *out,size_t *size)
{
    const MfDesfireApplication *app=target->app;
    if(!app)return DF_APP_NOT_FOUND;
    if(length!=(cmd[0]==0xf5 || cmd[0]==0x6c?2:8))return DF_LENGTH;
    unsigned index=0,count=simple_array_get_count(app->file_ids);
    while(index<count && *(const uint8_t *)simple_array_cget(app->file_ids,index)!=cmd[1])index++;
    if(index==count || index>=simple_array_get_count(app->file_settings))return DF_FILE_NOT_FOUND;
    const MfDesfireFileSettings *file=simple_array_cget(app->file_settings,index);
    if(cmd[0]==0xf5)return app->key_settings.is_free_directory_list?file_settings(file,out,size):DF_PERMISSION;
    if(!plain_public(file) || index>=simple_array_get_count(app->file_data))return DF_PERMISSION;
    const MfDesfireFileData *data=simple_array_cget(app->file_data,index);
    size_t captured=simple_array_get_count(data->data),total,offset,take;
    if(cmd[0]==0x6c){
        if(file->type!=MfDesfireFileTypeValue)return DF_COMMAND;
        total=take=4;offset=0;
    }else{
        size_t start=read_le24(cmd+2),requested=read_le24(cmd+5),count,unit;
        if(cmd[0]==0xbd || cmd[0]==0xad){
            if(file->type>MfDesfireFileTypeBackup)return DF_COMMAND;
            count=file->data.size;unit=1;
        }else{
            if(file->type!=MfDesfireFileTypeLinearRecord && file->type!=MfDesfireFileTypeCyclicRecord)return DF_COMMAND;
            count=file->record.cur;unit=file->record.size;
        }
        if(!unit || count>4096/unit || start>count || requested>count-start)return DF_BOUNDARY;
        total=count*unit;offset=start*unit;take=(requested?requested:count-start)*unit;
    }
    if(captured<total)return DF_PERMISSION;
    target->remaining=take?(const uint8_t *)simple_array_cget_data(data->data)+offset:NULL;
    target->remaining_size=take;
    return next_data(target,out,size);
}

static uint8_t native_command(FlipperDesfireTarget *target,const uint8_t *cmd,size_t length,uint8_t *out,size_t *size)
{
    *size=0;
    if(!length)return DF_LENGTH;
    if(cmd[0]==DF_MORE){
        if(length!=1)return DF_LENGTH;
        if(target->version_step)return version_frame(target,out,size);
        return target->remaining_size?next_data(target,out,size):DF_COMMAND;
    }
    target->remaining=NULL;target->remaining_size=0;target->version_step=0;
    const MfDesfireData *card=target->data;
    const MfDesfireApplication *app=target->app;
    const MfDesfireKeySettings *settings=app?&app->key_settings:&card->master_key_settings;
    switch(cmd[0]){
    case 0x60:return length==1?version_frame(target,out,size):DF_LENGTH;
    case 0x5a:
        if(length!=4)return DF_LENGTH;
        if(!(cmd[1]|cmd[2]|cmd[3])){target->app=NULL;return DF_OK;}
        for(unsigned i=0;i<simple_array_get_count(card->application_ids) &&
                         i<simple_array_get_count(card->applications);i++)
            if(!memcmp(simple_array_cget(card->application_ids,i),cmd+1,3)){
                target->app=simple_array_cget(card->applications,i);return DF_OK;
            }
        return DF_APP_NOT_FOUND;
    case 0x6e:
        if(length!=1)return DF_LENGTH;
        if(!card->free_memory.is_present)return DF_COMMAND;
        append_le(&out,card->free_memory.bytes_free,3);*size=3;return DF_OK;
    case 0x45:return length==1?key_settings(settings,out,size):DF_LENGTH;
    case 0x64:{
        if(length!=2)return DF_LENGTH;
        if(!settings->is_free_directory_list)return DF_PERMISSION;
        const SimpleArray *versions=app?app->key_versions:card->master_key_versions;
        if(cmd[1]>=simple_array_get_count(versions))return DF_BOUNDARY;
        out[0]=*(const uint8_t *)simple_array_cget(versions,cmd[1]);*size=1;return DF_OK;
    }
    case 0x6a:case 0x6f:{
        if(length!=1)return DF_LENGTH;
        bool applications=cmd[0]==0x6a;
        if(applications?app!=NULL:app==NULL)return DF_COMMAND;
        if(!settings->is_free_directory_list)return DF_PERMISSION;
        const SimpleArray *ids=applications?card->application_ids:app->file_ids;
        target->remaining_size=simple_array_get_count(ids)*(applications?3u:1u);
        target->remaining=target->remaining_size?simple_array_cget_data(ids):NULL;
        return next_data(target,out,size);
    }
    case 0xf5:case 0xbd:case 0xad:case 0x6c:case 0xbb:case 0xab:
        return file_command(target,cmd,length,out,size);
    case 0x0a:case 0x1a:case 0xaa:case 0x71:case 0x77:case 0x3d:case 0x8d:
        return DF_PERMISSION;
    default:return DF_COMMAND;
    }
}

FlipperDesfireTarget *flipper_desfire_target_alloc(const uint8_t *document,size_t length,
                                                  const uint8_t *uid,size_t uid_len)
{
    if(!document || !uid)return NULL;
    MfDesfireData *data=flipper_nfc_file_desfire(document,length);
    if(!data)return NULL;
    const Iso14443_3aData *identity=data->iso14443_4a_data->iso14443_3a_data;
    FlipperDesfireTarget *target=NULL;
    if(identity->uid_len==uid_len && !memcmp(identity->uid,uid,uid_len) &&
       simple_array_get_count(data->applications))target=calloc(1,sizeof *target);
    if(target)target->data=data;
    else mf_desfire_free(data);
    return target;
}

void flipper_desfire_target_free(FlipperDesfireTarget *target)
{
    if(target){mf_desfire_free(target->data);free(target);}
}

void flipper_desfire_target_reset(FlipperDesfireTarget *target)
{
    MfDesfireData *data=target->data;
    *target=(FlipperDesfireTarget){.data=data};
}

static void application_response(FlipperDesfireTarget *target)
{
    const uint8_t *cmd=target->command;
    size_t length=target->command_size,size=0;
    if(cmd[0]==0x90){
        uint8_t native[64],status=DF_LENGTH;
        if(length>=5 && !cmd[2] && !cmd[3] &&
           ((length==5 && !cmd[4]) || (length>=6 && length==cmd[4]+6u && !cmd[length-1]))){
            native[0]=cmd[1];
            if(cmd[4])memcpy(native+1,cmd+5,cmd[4]);
            status=native_command(target,native,1u+cmd[4],target->reply,&size);
        }
        target->reply[size++]=0x91;target->reply[size++]=status;
    }else{
        uint8_t status=native_command(target,cmd,length,target->reply+1,&size);
        target->reply[0]=status;size++;
    }
    target->reply_size=size;target->reply_at=0;
    target->command_size=0;
}

static size_t response_block(FlipperDesfireTarget *target)
{
    size_t count=target->reply_size-target->reply_at;
    if(count>target->frame_limit)count=target->frame_limit;
    target->last[0]=2|target->tx_sequence|
        (target->reply_at+count<target->reply_size?0x10:0);
    memcpy(target->last+1,target->reply+target->reply_at,count);
    target->reply_at+=count;target->tx_sequence^=1;
    return target->last_size=count+1;
}

size_t flipper_desfire_target_frame(FlipperDesfireTarget *target,const uint8_t *rx,size_t length,
                                  uint8_t response[64])
{
    if(!target || !rx || !length || !response)return 0;
    uint8_t pcb=rx[0];
    if(pcb==0xe0 && length==2){
        static const uint16_t fsd[]={16,24,32,40,48,64,96,128,256};
        unsigned index=rx[1]>>4;
        if(index>=sizeof fsd/sizeof *fsd)return 0;
        flipper_desfire_target_reset(target);
        target->frame_limit=(fsd[index]<64?fsd[index]:64)-3;
        response[0]=2;response[1]=5; /* ATS: FSCI 5, no CID or NAD. */
        return 2;
    }
    if(!target->frame_limit)return 0;
    if(pcb==0xc2 && length==1){flipper_desfire_target_reset(target);response[0]=pcb;return 1;}
    if((pcb&0xee)==2 && length>1){
        if((pcb&1)==target->rx_sequence){
            if(target->reply_at<target->reply_size || length-1>sizeof target->command-target->command_size)
                return 0;
            memcpy(target->command+target->command_size,rx+1,length-1);target->command_size+=length-1;
            target->rx_sequence^=1;
            if(pcb&0x10){
                target->last[0]=0xa2|target->rx_sequence;target->last_size=1;
            }else{
                application_response(target);response_block(target);
            }
        }
    }else if((pcb&0xfe)==0xa2 && length==1){
        if((pcb&1)==target->tx_sequence && target->reply_at<target->reply_size)response_block(target);
        else if(target->reply_at==target->reply_size)return 0;
    }else if((pcb&0xfe)!=0xb2 || length!=1)return 0;
    if(target->last_size)memcpy(response,target->last,target->last_size);
    return target->last_size;
}
