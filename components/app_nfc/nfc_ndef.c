#include "nfc_ndef.h"
#include "nfc_memory.h"
#include <stdlib.h>
#include <string.h>

static const char *const uri_prefix[]={
    "", "http://www.", "https://www.", "http://", "https://", "tel:", "mailto:",
    "ftp://anonymous:anonymous@", "ftp://ftp.", "ftps://", "sftp://", "smb://",
    "nfs://", "ftp://", "dav://", "news:", "telnet://", "imap:", "rtsp://",
    "urn:", "pop:", "sip:", "sips:", "tftp:", "btspp://", "btl2cap://",
    "btgoep://", "tcpobex://", "irdaobex://", "file://", "urn:epc:id:",
    "urn:epc:tag:", "urn:epc:pat:", "urn:epc:raw:", "urn:epc:", "urn:nfc:",
};

/* A Type-2 data area is at most 255 units of eight bytes. Lock and
 * Memory Control TLVs describe physical bytes to skip in the logical stream. */
typedef struct {
    const uint8_t *data;
    size_t at,end;
    uint8_t *skip;
} tlv_cursor_t;

static int tlv_byte(tlv_cursor_t *cursor)
{
    while(cursor->at<cursor->end) {
        size_t at=cursor->at++;
        size_t relative=at>=16?at-16:0;
        if(!cursor->skip || !(cursor->skip[relative/8] & (1u<<(relative%8))))
            return cursor->data[at];
    }
    return -1;
}

static bool tlv_skip_area(tlv_cursor_t *cursor,int type)
{
    int location=tlv_byte(cursor),count=tlv_byte(cursor),layout=tlv_byte(cursor);
    if(location<0 || count<0 || layout<0 || !(layout&15))return false;
    size_t at=(size_t)(location>>4) * (1u<<(layout&15))+(location&15);
    size_t bytes=count?count:256;
    if(type==1)bytes=(bytes+7)/8;
    if(at<cursor->at)return false;
    while(bytes-- && at<cursor->end) {
        size_t relative=at++-16;
        cursor->skip[relative/8]|=1u<<(relative%8);
    }
    return true;
}

static void tlv_messages(tlv_cursor_t cursor,nfc_ndef_record_cb visit,void *context)
{
    int type;
    while((type=tlv_byte(&cursor))>=0 && type!=0xfe) {
        if(type==0)continue;
        int size=tlv_byte(&cursor);
        if(size==255) {
            int high=tlv_byte(&cursor),low=tlv_byte(&cursor);
            if(high<0 || low<0)return;
            size=high*256+low;
        }
        if(size<0 || (size_t)size>cursor.end-cursor.at)return;
        if(cursor.skip && (type==1 || type==2)) {
            if(size!=3 || !tlv_skip_area(&cursor,type))return;
        } else if(type==3 && size) {
            if(!cursor.skip) {
                nfc_ndef_each(cursor.data+cursor.at,size,visit,context);
                cursor.at+=size;
                continue;
            }
            uint8_t *message=malloc(size);
            if(!message)return;
            int i=0,byte;
            while(i<size && (byte=tlv_byte(&cursor))>=0)message[i++]=byte;
            if(i==size)nfc_ndef_each(message,size,visit,context);
            free(message);
            if(i!=size)return;
        } else {
            while(size--)if(tlv_byte(&cursor)<0)return;
        }
    }
}

static bool classic_blocks(const board_nfc_tag_t *tag,unsigned first,unsigned count)
{
    for(unsigned i=0;i<count;i++)if(!nfc_classic_valid(tag->valid_blocks,first+i))return false;
    return true;
}

static bool mad_crc(const uint8_t *p,unsigned size)
{
    uint8_t crc=0xe3;
    for(unsigned i=1;i<size;i++) {
        crc^=p[i];
        for(unsigned b=0;b<8;b++)crc=(crc<<1) ^ ((crc&0x80)?0x1d:0);
    }
    return crc==p[0];
}

/* NXP AN10787 and AN1305: MAD sector directory, NFC AID 03E1, and
 * linear data made from the referenced sectors without their trailers. */
static void classic_messages(const board_nfc_tag_t *tag,const uint8_t *data,size_t length,
                             nfc_ndef_record_cb visit,void *context)
{
    if(length!=16u*tag->blocks || (tag->blocks!=20 && tag->blocks!=64 && tag->blocks!=256) ||
       !classic_blocks(tag,1,3) || !(data[57]&0x80) || !mad_crc(data+16,32))return;
    unsigned version=data[57]&3;
    if(version!=1 && version!=2)return;
    bool mad2=version==2 && tag->blocks==256 && classic_blocks(tag,64,3) && mad_crc(data+1024,48);
    unsigned sectors=tag->blocks==20?5:mad2?40:16;
    uint8_t *linear=NULL;
    size_t size=0;
    for(unsigned sector=1;sector<sectors;sector++) {
        if(sector==16)continue;
        const uint8_t *aid=sector<16?data+16+2*sector:data+1024+2*(sector-16);
        if(aid[0]!=0x03 || aid[1]!=0xe1)continue;
        unsigned first=sector<32?sector*4:128+(sector-32)*16;
        unsigned blocks=sector<32?3:15;
        for(unsigned i=0;i<blocks;i++) {
            if(!classic_blocks(tag,first+i,1))goto present;
            if(!linear)linear=malloc(length);
            if(!linear)return;
            memcpy(linear+size,data+(first+i)*16u,16);
            size+=16;
        }
    }
present:
    if(size)tlv_messages((tlv_cursor_t){.data=linear,.end=size},visit,context);
    free(linear);
}

void nfc_ndef_memory(const board_nfc_tag_t *tag,const uint8_t *data,size_t length,
                     nfc_ndef_record_cb visit,void *context)
{
    if(!tag || !data || !visit)return;
    if(tag->type==BOARD_NFC_T_CLASSIC) {
        classic_messages(tag,data,length,visit,context);
    } else if(tag->type==BOARD_NFC_T_ULTRALIGHT && length>=16 && data[12]==0xe1 &&
              data[13]>>4==1 && !(data[15]>>4)) {
        size_t end=16+(size_t)data[14]*8;
        uint8_t skip[255]={0};
        tlv_messages((tlv_cursor_t){.data=data,.at=16,.end=end<length?end:length,.skip=skip},visit,context);
    } else if(tag->type==BOARD_NFC_T_ISO15693 && length>=4 &&
              (data[0]==0xe1 || data[0]==0xe2) && (data[1]&0xcc)==0x40) {
        unsigned header=data[2]?4:8;
        if(length<header || (header==8 && data[0]!=0xe2))return;
        size_t units=header==4?data[2]:((unsigned)data[6]<<8)|data[7];
        size_t end=header+units*8;
        tlv_messages((tlv_cursor_t){.data=data,.at=header,.end=end<length?end:length},visit,context);
    }
}

static uint32_t read_utf8(const uint8_t **data,size_t *size)
{
    uint32_t first=*(*data)++;
    --*size;
    if(first<0x80)return first;
    unsigned count=first>=0xf0?3:first>=0xe0?2:1;
    if(first<0xc2 || first>0xf4 || *size<count)return 0xfffd;
    uint32_t value=first & (0x7f >> (count+1));
    for(unsigned i=0;i<count;i++) {
        uint8_t next=(*data)[i];
        if((next&0xc0)!=0x80)return 0xfffd;
        value=(value<<6)|(next&0x3f);
    }
    *data+=count;*size-=count;
    if((count==2 && value<0x800) || (count==3 && value<0x10000) ||
       value>0x10ffff || (value>=0xd800 && value<=0xdfff))return 0xfffd;
    return value;
}

static uint16_t read_unit(const uint8_t *p,bool little)
{
    return little?((uint16_t)p[1]<<8)|p[0]:((uint16_t)p[0]<<8)|p[1];
}

static uint32_t read_utf16(const uint8_t **data,size_t *size,bool little)
{
    if(*size<2){*size=0;return 0xfffd;}
    uint32_t first=read_unit(*data,little);
    *data+=2;*size-=2;
    if(first<0xd800 || first>0xdfff)return first;
    if(first>=0xdc00 || *size<2)return 0xfffd;
    uint32_t next=read_unit(*data,little);
    if(next<0xdc00 || next>0xdfff)return 0xfffd;
    *data+=2;*size-=2;
    return 0x10000+((first-0xd800)<<10)+(next-0xdc00);
}

static size_t write_utf8(char *p,uint32_t value)
{
    if(value<0x80){p[0]=(char)value;return 1;}
    unsigned count=value<0x800?2:value<0x10000?3:4;
    for(unsigned i=count-1;i>0;i--){p[i]=(char)(0x80|(value&0x3f));value>>=6;}
    p[0]=(char)((0xff << (8-count))|value);
    return count;
}

static void present(const uint8_t *p,size_t size,bool uri,const char *prefix,bool utf16,
                    nfc_ndef_record_cb visit,void *context)
{
    char value[512];
    size_t used=strlen(prefix);
    memcpy(value,prefix,used);
    bool little=false;
    if(utf16 && size>=2) {
        uint16_t bom=read_unit(p,false);
        if(bom==0xfeff || bom==0xfffe){little=bom==0xfffe;p+=2;size-=2;}
    }
    while(size && sizeof value-used>=8) {
        uint32_t cp=utf16?read_utf16(&p,&size,little):read_utf8(&p,&size);
        if(cp=='\r' && !uri) {
            if(size && ((!utf16 && *p=='\n') || (utf16 && size>=2 && read_unit(p,little)=='\n')))
                continue;
            cp='\n';
        }
        if((cp<0x20 && (uri || cp!='\n')) || (cp>=0x7f && cp<=0x9f))cp=0xfffd;
        used+=write_utf8(value+used,cp);
    }
    if(size){memcpy(value+used,"...",3);used+=3;}
    value[used]=0;
    if(used)visit(uri,value,context);
}

static bool walk(const uint8_t *p,size_t size,nfc_ndef_record_cb visit,void *context,unsigned depth)
{
    bool first=true,chunk=false;
    while(size>=3) {
        uint8_t flags=p[0],type_size=p[1],tnf=flags&7;
        bool end=flags&0x40,more=flags&0x20,id=flags&8;
        unsigned length_size=flags&0x10?1:4;
        size_t header=2+length_size+id;
        if(first!=(bool)(flags&0x80) || size<header || (end && more) ||
           chunk!=(tnf==6) || (chunk && (id || type_size)))return false;
        uint32_t payload_size=0;
        for(unsigned i=0;i<length_size;i++)payload_size=(payload_size<<8)|p[2+i];
        unsigned id_size=id?p[header-1]:0;
        size_t body=header+type_size+id_size;
        if(body>size || payload_size>size-body)return false;
        const uint8_t *type=p+header,*payload=p+body;
        if(visit && !more && !chunk) {
            if(tnf==1 && type_size==1 && type[0]=='T' && payload_size) {
                unsigned skip=1+(payload[0]&0x3f);
                if(!(payload[0]&0x40) && skip<=payload_size)
                    present(payload+skip,payload_size-skip,false,"",payload[0]&0x80,visit,context);
            } else if(tnf==1 && type_size==1 && type[0]=='U' && payload_size &&
                      payload[0]<sizeof uri_prefix/sizeof uri_prefix[0]) {
                present(payload+1,payload_size-1,true,uri_prefix[payload[0]],false,visit,context);
            } else if(tnf==3 && type_size) {
                present(type,type_size,true,"",false,visit,context);
            } else if(!depth && tnf==1 && type_size==2 && !memcmp(type,"Sp",2) &&
                      walk(payload,payload_size,NULL,NULL,1)) {
                walk(payload,payload_size,visit,context,1);
            }
        }
        size-=body+payload_size;
        p+=body+payload_size;
        if(end)return !size;
        first=false;chunk=more;
    }
    return false;
}

bool nfc_ndef_each(const uint8_t *message,size_t length,nfc_ndef_record_cb visit,void *context)
{
    return message && visit && walk(message,length,NULL,NULL,0) && walk(message,length,visit,context,0);
}
