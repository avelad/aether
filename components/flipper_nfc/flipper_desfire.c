/* Bounded DESFire read cryptography: no card/key/configuration writes. */
#include "flipper_desfire.h"
#include <mbedtls/aes.h>
#include <mbedtls/des.h>
#include <mbedtls/platform_util.h>
#include <stdlib.h>
#include <string.h>

static size_t block_size(const flipper_desfire_t *s){return s->cipher==NFC_DESFIRE_AES?16:8;}
static bool stopped(const flipper_desfire_t *s){return s->stop && *s->stop;}
static bool equal(const uint8_t *a,const uint8_t *b,size_t n){uint8_t diff=0;for(size_t i=0;i<n;i++)diff|=a[i]^b[i];return !diff;}
void flipper_desfire_clear(flipper_desfire_t *s){
    mbedtls_platform_zeroize(s->key,sizeof s->key);mbedtls_platform_zeroize(s->iv,sizeof s->iv);
    mbedtls_platform_zeroize(s->ev2_mac_key,sizeof s->ev2_mac_key);
    memset(s->transaction,0,sizeof s->transaction);
    s->counter=0;s->ev2=false;s->authenticated=false;s->key_number=0xff;
}
static bool ecb(const flipper_desfire_t *s,bool encrypt,const uint8_t *in,uint8_t *out){
    int result=-1;
    if(s->cipher==NFC_DESFIRE_AES){
        mbedtls_aes_context ctx;mbedtls_aes_init(&ctx);
        result=encrypt?mbedtls_aes_setkey_enc(&ctx,s->key,128):mbedtls_aes_setkey_dec(&ctx,s->key,128);
        if(!result)result=mbedtls_aes_crypt_ecb(&ctx,encrypt?MBEDTLS_AES_ENCRYPT:MBEDTLS_AES_DECRYPT,in,out);
        mbedtls_aes_free(&ctx);
    }else if(s->cipher==NFC_DESFIRE_DES){
        mbedtls_des_context ctx;mbedtls_des_init(&ctx);
        result=encrypt?mbedtls_des_setkey_enc(&ctx,s->key):mbedtls_des_setkey_dec(&ctx,s->key);
        if(!result)result=mbedtls_des_crypt_ecb(&ctx,in,out);
        mbedtls_des_free(&ctx);
    }else{
        mbedtls_des3_context ctx;mbedtls_des3_init(&ctx);
        if(s->cipher==NFC_DESFIRE_2K3DES)
            result=encrypt?mbedtls_des3_set2key_enc(&ctx,s->key):mbedtls_des3_set2key_dec(&ctx,s->key);
        else result=encrypt?mbedtls_des3_set3key_enc(&ctx,s->key):mbedtls_des3_set3key_dec(&ctx,s->key);
        if(!result)result=mbedtls_des3_crypt_ecb(&ctx,in,out);
        mbedtls_des3_free(&ctx);
    }
    return !result;
}
static bool cbc(flipper_desfire_t *s,uint8_t *data,size_t n,bool send,bool encrypt){
    size_t b=block_size(s);if(n%b)return false;
    uint8_t saved[16],out[16];
    for(size_t p=0;p<n;p+=b){
        if(send){for(size_t i=0;i<b;i++)data[p+i]^=s->iv[i];}
        else memcpy(saved,data+p,b);
        if(!ecb(s,encrypt,data+p,out))return false;
        if(send)memcpy(s->iv,out,b);
        else{for(size_t i=0;i<b;i++)out[i]^=s->iv[i];memcpy(s->iv,saved,b);}
        memcpy(data+p,out,b);
    }
    return true;
}
static void shift(uint8_t *data,size_t n){
    uint8_t carry=0;for(size_t i=n;i;i--){uint8_t next=data[i-1]>>7;data[i-1]=(data[i-1]<<1)|carry;carry=next;}
}
bool flipper_desfire_cmac(flipper_desfire_t *s,const uint8_t *data,size_t n,uint8_t mac[16]){
    size_t b=block_size(s);uint8_t sub[16]={0},part[16];
    if(!ecb(s,true,sub,sub))return false;
    bool high=sub[0]&0x80;shift(sub,b);if(high)sub[b-1]^=b==16?0x87:0x1b;
    bool complete=n && !(n%b);
    if(!complete){high=sub[0]&0x80;shift(sub,b);if(high)sub[b-1]^=b==16?0x87:0x1b;}
    size_t prefix=n?((n-1)/b)*b:0;
    for(size_t p=0;p<prefix;p+=b){memcpy(part,data+p,b);if(!cbc(s,part,b,true,true))return false;}
    memset(part,0,sizeof part);if(n>prefix)memcpy(part,data+prefix,n-prefix);
    if(!complete)part[n-prefix]=0x80;
    for(size_t i=0;i<b;i++)part[i]^=sub[i];
    if(!cbc(s,part,b,true,true))return false;
    memcpy(mac,s->iv,b);return true;
}
static bool frame(flipper_desfire_t *s,const uint8_t *tx,size_t n,uint8_t *rx,size_t cap,size_t *got){
    *got=0;return !stopped(s) && s->exchange && s->exchange(s->context,tx,n,rx,cap,got) && *got<=cap;
}
static void rotate(uint8_t *p,size_t n){uint8_t first=p[0];memmove(p,p+1,n-1);p[n-1]=first;}

/* NXP MF2DL(H)x0, sections 9.1.4, 9.1.5 and 9.1.7. */
static bool authenticate_ev2(flipper_desfire_t *s,const nfc_desfire_key_t *key)
{
    const uint8_t start[]={0x71,key->number,0};
    uint8_t reply[33],token[33]={0xaf},vector[32]={0xa5,0x5a,0,1,0,0x80},enc[16];
    uint8_t *a=token+1,*b=token+17;
    size_t got;bool ok=false;
    s->cipher=NFC_DESFIRE_AES;
    memcpy(s->key,key->bytes,16);
    if(!frame(s,start,sizeof start,reply,sizeof reply,&got) || got!=17 || reply[0]!=0xaf)goto done;
    memcpy(b,reply+1,16);
    if(!cbc(s,b,16,false,false))goto done;
    s->random(s->random_context,a,16);
    memcpy(vector+6,a,2);
    for(unsigned i=0;i<6;i++)vector[8+i]=a[2+i]^b[i];
    memcpy(vector+14,b+6,10);memcpy(vector+24,a+8,8);
    rotate(b,16);
    /* Save the expected RndA' before the outgoing CBC overwrites RndA. */
    memcpy(enc,a,16);rotate(enc,16);
    memset(s->iv,0,sizeof s->iv);
    if(!cbc(s,token+1,32,true,true) || !frame(s,token,sizeof token,reply,sizeof reply,&got) ||
       got!=33 || reply[0])goto done;
    memset(s->iv,0,sizeof s->iv);
    if(!cbc(s,reply+1,32,false,false) || !equal(enc,reply+5,16) ||
       !equal(reply+27,(const uint8_t[6]){0},6))goto done;
    memset(s->iv,0,sizeof s->iv);
    if(!flipper_desfire_cmac(s,vector,sizeof vector,enc))goto done;
    vector[0]=0x5a;vector[1]=0xa5;memset(s->iv,0,sizeof s->iv);
    if(!flipper_desfire_cmac(s,vector,sizeof vector,s->ev2_mac_key))goto done;
    memcpy(s->key,enc,16);memcpy(s->transaction,reply+1,4);
    memset(s->iv,0,sizeof s->iv);
    s->ev2=s->authenticated=true;s->key_number=key->number;ok=true;
done:
    mbedtls_platform_zeroize(reply,sizeof reply);mbedtls_platform_zeroize(token,sizeof token);
    mbedtls_platform_zeroize(vector,sizeof vector);mbedtls_platform_zeroize(enc,sizeof enc);
    if(!ok)flipper_desfire_clear(s);
    return ok;
}

bool flipper_desfire_authenticate(flipper_desfire_t *s,const nfc_desfire_key_t *key){
    if(!s || !key || !s->random || key->number>13 || key->cipher<NFC_DESFIRE_DES || key->cipher>NFC_DESFIRE_AES_EV2)return false;
    flipper_desfire_clear(s);
    if(key->cipher==NFC_DESFIRE_AES_EV2)return authenticate_ev2(s,key);
    s->cipher=key->cipher;memcpy(s->key,key->bytes,sizeof s->key);
    bool legacy=s->cipher<=NFC_DESFIRE_2K3DES;
    uint8_t cmd[]={s->cipher==NFC_DESFIRE_AES?0xaa:legacy?0x0a:0x1a,key->number};
    uint8_t reply[17],a[16],b[16],token[33];size_t got=0,n=legacy?8:16;bool ok=false;
    if(!frame(s,cmd,sizeof cmd,reply,sizeof reply,&got) || got!=n+1 || reply[0]!=0xaf)goto done;
    memcpy(b,reply+1,n);if(!cbc(s,b,n,false,false))goto done;
    s->random(s->random_context,a,n);token[0]=0xaf;memcpy(token+1,a,n);memcpy(token+1+n,b,n);rotate(token+1+n,n);
    if(legacy)memset(s->iv,0,sizeof s->iv);
    if(!cbc(s,token+1,2*n,true,!legacy) || !frame(s,token,2*n+1,reply,sizeof reply,&got) || got!=n+1 || reply[0])goto done;
    if(legacy)memset(s->iv,0,sizeof s->iv);
    if(!cbc(s,reply+1,n,false,false))goto done;
    rotate(a,n);if(!equal(a,reply+1,n))goto done;
    /* Undo the rotation before deriving the DESFire session key. */
    uint8_t last=a[n-1];memmove(a+1,a,n-1);a[0]=last;
    mbedtls_platform_zeroize(s->key,sizeof s->key);memcpy(s->key,a,4);memcpy(s->key+4,b,4);
    if(s->cipher==NFC_DESFIRE_2K3DES){memcpy(s->key+8,a+4,4);memcpy(s->key+12,b+4,4);}
    else if(s->cipher==NFC_DESFIRE_AES){memcpy(s->key+8,a+12,4);memcpy(s->key+12,b+12,4);}
    else if(s->cipher==NFC_DESFIRE_3K3DES){
        memcpy(s->key+8,a+6,4);memcpy(s->key+12,b+6,4);memcpy(s->key+16,a+12,4);memcpy(s->key+20,b+12,4);
    }
    memset(s->iv,0,sizeof s->iv);s->authenticated=true;s->key_number=key->number;ok=true;
done:
    mbedtls_platform_zeroize(a,sizeof a);mbedtls_platform_zeroize(b,sizeof b);mbedtls_platform_zeroize(token,sizeof token);
    mbedtls_platform_zeroize(reply,sizeof reply);if(!ok)flipper_desfire_clear(s);return ok;
}
static uint32_t crc32(const uint8_t *data,size_t n){
    uint32_t crc=UINT32_MAX;for(size_t i=0;i<n;i++){crc^=data[i];for(unsigned bit=0;bit<8;bit++)crc=(crc>>1)^(0xedb88320u&-(crc&1));}return crc;
}
static uint16_t crc16(const uint8_t *data,size_t n){
    uint16_t crc=0x6363;for(size_t i=0;i<n;i++){uint8_t b=data[i]^(uint8_t)crc;b^=b<<4;crc=(crc>>8)^((uint16_t)b<<8)^((uint16_t)b<<3)^(b>>4);}return crc;
}
static bool unprotect(flipper_desfire_t *s,uint8_t mode,uint8_t *data,size_t *size,size_t expected){
    size_t n=*size,b=block_size(s);bool legacy=s->cipher<=NFC_DESFIRE_2K3DES;
    if(!s->authenticated || !n)return true;
    if(mode==3){
        if(legacy)memset(s->iv,0,sizeof s->iv);
        if(!cbc(s,data,n,false,false))return false;
        size_t crc_size=legacy?2:4;
        size_t first=expected?expected:(n>b+crc_size?n-b-crc_size:0);
        for(size_t p=first;p+crc_size<=n && (!expected || p==expected);p++){
            bool valid;
            if(legacy)valid=crc16(data,p+2)==0;
            else{
                uint32_t crc=crc32(data,p);uint8_t status=0;
                crc^=status;for(unsigned bit=0;bit<8;bit++)crc=(crc>>1)^(0xedb88320u&-(crc&1));
                valid=true;for(unsigned i=0;i<4;i++)if(data[p+i]!=(uint8_t)(crc>>(8*i)))valid=false;
            }
            if(!valid)continue;
            for(size_t i=p+crc_size;i<n;i++)if(data[i] && !(i==p+crc_size && data[i]==0x80))valid=false;
            if(valid){*size=p;return true;}
        }
        return false;
    }
    if(legacy){
        if(!mode)return true;
        if(n<4)return false;
        size_t plain=n-4,padded=plain?(plain+b-1)/b*b:b;uint8_t mac[16]={0};memset(s->iv,0,sizeof s->iv);
        for(size_t p=0;p<padded;p+=b){memset(mac,0,b);size_t take=p<plain?plain-p:0;if(take>b)take=b;if(take)memcpy(mac,data+p,take);if(!cbc(s,mac,b,true,true))return false;}
        if(!equal(mac,data+plain,4))return false;
        *size=plain;return true;
    }
    if(n<8)return false;
    size_t plain=n-8;uint8_t received[8],mac[16];memcpy(received,data+plain,8);data[plain]=0;
    if(!flipper_desfire_cmac(s,data,plain+1,mac) || !equal(mac,received,8))return false;
    *size=plain;return true;
}

static void ev2_prefix(const flipper_desfire_t *s,uint8_t code,uint8_t out[7])
{
    out[0]=code;out[1]=(uint8_t)s->counter;out[2]=s->counter>>8;
    memcpy(out+3,s->transaction,4);
}

static bool ev2_mac(const flipper_desfire_t *s,const uint8_t *data,size_t size,uint8_t out[8])
{
    flipper_desfire_t mac={.cipher=NFC_DESFIRE_AES};uint8_t full[16];
    memcpy(mac.key,s->ev2_mac_key,16);
    bool ok=flipper_desfire_cmac(&mac,data,size,full);
    if(ok)for(unsigned i=0;i<8;i++)out[i]=full[2*i+1];
    flipper_desfire_clear(&mac);mbedtls_platform_zeroize(full,sizeof full);
    return ok;
}

static bool ev2_crypt(flipper_desfire_t *s,bool sending,uint8_t *data,size_t size)
{
    uint8_t iv[16]={sending?0xa5:0x5a,sending?0x5a:0xa5};
    memcpy(iv+2,s->transaction,4);iv[6]=(uint8_t)s->counter;iv[7]=s->counter>>8;
    return ecb(s,true,iv,s->iv) && cbc(s,data,size,sending,sending);
}

static int ev2_command(flipper_desfire_t *s,const uint8_t *header,size_t header_size,uint8_t mode,
                       const uint8_t *input,size_t input_size,uint8_t *out,size_t cap,size_t *got)
{
    uint8_t tx[8+NFC_DESFIRE_WRITE_MAX+16+8],mac_data[7+sizeof tx],rx[513];
    if(s->counter==UINT16_MAX || header_size>8 || input_size>NFC_DESFIRE_WRITE_MAX){
        flipper_desfire_clear(s);return -2;
    }
    uint8_t *data=malloc(cap+39);
    if(!data)return -1;
    memcpy(tx,header,header_size);
    if(input_size)memcpy(tx+header_size,input,input_size);
    size_t size=header_size+input_size;
    int result=-2;size_t total=0;
    if(mode==3 && input_size) {
        size_t padded=(input_size+16)&~(size_t)15;
        tx[size]=0x80;memset(tx+size+1,0,padded-input_size-1);
        if(!ev2_crypt(s,true,tx+header_size,padded))goto done;
        size=header_size+padded;
    }
    if(mode) {
        ev2_prefix(s,tx[0],mac_data);memcpy(mac_data+7,tx+1,size-1);
        if(!ev2_mac(s,mac_data,size+6,tx+size))goto done;
        size+=8;
    }
    s->counter++;
    const uint8_t more=0xaf;const uint8_t *command=tx;
    result=-1;
    for(unsigned round=0;round<256;round++){
        size_t n;
        if(!frame(s,command,size,rx,sizeof rx,&n) || !n)break;
        if(rx[0] && rx[0]!=more){result=rx[0];break;}
        if(n-1>cap+32-total)break;
        memcpy(data+7+total,rx+1,n-1);total+=n-1;
        if(!rx[0]){
            if(mode){
                uint8_t mac[8];result=-2;
                if(total<8)break;
                total-=8;ev2_prefix(s,0,data);
                if(!ev2_mac(s,data,total+7,mac) || !equal(mac,data+7+total,8))break;
                if(mode==3 && total) {
                    if(!ev2_crypt(s,false,data+7,total))break;
                    const size_t floor=total-16;
                    while(total>floor && !data[7+total-1])total--;
                    if(total==floor || data[7+total-1]!=0x80)break;
                    total--;
                }
            }
            if(total>cap){result=-1;break;}
            if(total)memcpy(out,data+7,total);
            *got=total;result=0;break;
        }
        command=&more;size=1;
    }
done:
    mbedtls_platform_zeroize(data,cap+39);free(data);
    mbedtls_platform_zeroize(tx,sizeof tx);mbedtls_platform_zeroize(mac_data,sizeof mac_data);
    mbedtls_platform_zeroize(rx,sizeof rx);
    if(result)flipper_desfire_clear(s);
    return result;
}

int flipper_desfire_ev2_write(flipper_desfire_t *s,uint8_t file,uint32_t offset,uint8_t mode,
                             const uint8_t *data,size_t length)
{
    if(!s || !s->authenticated || !s->ev2 || file>31 || offset>0xffffff ||
       !data || !length || length>NFC_DESFIRE_WRITE_MAX || (mode!=0 && mode!=1 && mode!=3))return -1;
    uint8_t header[]={0x8d,file,(uint8_t)offset,(uint8_t)(offset>>8),(uint8_t)(offset>>16),
                      (uint8_t)length,(uint8_t)(length>>8),(uint8_t)(length>>16)};
    size_t got=0;
    return ev2_command(s,header,sizeof header,mode,data,length,NULL,0,&got);
}

int flipper_desfire_read_command(flipper_desfire_t *s,const uint8_t *tx,size_t size,
    uint8_t mode,uint8_t *out,size_t cap,size_t *got){
    if(!s || !tx || !size || !out || !got || cap>16384 || (mode!=0 && mode!=1 && mode!=3))return -1;
    switch(tx[0]){case 0x60:case 0x6e:case 0x45:case 0x64:case 0x6a:case 0x5a:
    case 0x6f:case 0xf5:case 0xbd:case 0x6c:case 0xbb:break;default:return -1;}
    *got=0;uint8_t mac[16];
    size_t expected=0;
    if(tx[0]==0xbd && size==8)expected=(size_t)tx[5]|(size_t)tx[6]<<8|(size_t)tx[7]<<16;
    else if(tx[0]==0x6c)expected=4;
    else if(tx[0]==0xbb)expected=cap;
    if(expected>cap)return -1;
    if(s->ev2) {
        /* SelectApplication ends the session. File data operations carry the
         * EV2 opcodes; authenticated directory commands use MACed mode. */
        if(tx[0]==0x5a)flipper_desfire_clear(s);
        else {
            if(size>8)return -1;
            uint8_t header[8];memcpy(header,tx,size);
            if(tx[0]==0xbd)header[0]=0xad;
            else if(tx[0]==0xbb)header[0]=0xab;
            else if(tx[0]!=0x6c)mode=1;
            return ev2_command(s,header,size,mode,NULL,0,out,cap,got);
        }
    }
    if(s->authenticated && s->cipher>=NFC_DESFIRE_3K3DES && !flipper_desfire_cmac(s,tx,size,mac))return -2;
    uint8_t *data=malloc(cap+32);if(!data)return -1;
    uint8_t rx[513],more=0xaf;size_t total=0;int result=-1;
    for(unsigned round=0;round<256;round++){
        size_t n=0;if(!frame(s,tx,size,rx,sizeof rx,&n) || !n)break;
        if(rx[0] && rx[0]!=0xaf){result=rx[0];break;}
        if(n-1>cap+32-total)break;
        memcpy(data+total,rx+1,n-1);total+=n-1;
        if(!rx[0]){
            if(!unprotect(s,mode,data,&total,expected)){result=-2;break;}
            if(total>cap)break;
            memcpy(out,data,total);*got=total;result=0;break;
        }
        tx=&more;size=1;
    }
    mbedtls_platform_zeroize(data,cap+32);free(data);
    if(result)flipper_desfire_clear(s);
    return result;
}
