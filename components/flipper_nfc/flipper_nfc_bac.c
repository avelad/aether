#include "flipper_nfc_bac.h"
#include "flipper_nfc_file_i.h"
#include <mbedtls/des.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha1.h>
#include <string.h>

const uint8_t flipper_bac_aid[]={0xa0,0,0,2,0x47,0x10,1};

typedef struct {
    uint8_t enc[16], mac[16], ssc[8];
} Bac;

static bool equal(const uint8_t *a,const uint8_t *b,size_t size)
{
    uint8_t diff=0;
    for(size_t i=0;i<size;i++)diff|=a[i]^b[i];
    return diff==0;
}

static bool derive(Bac *bac,const uint8_t seed[16])
{
    uint8_t input[20]={0},hash[20];
    memcpy(input,seed,16);
    input[19]=1;
    bool ok=mbedtls_sha1(input,sizeof input,hash)==0;
    if(ok)memcpy(bac->enc,hash,16);
    input[19]=2;
    ok=ok && mbedtls_sha1(input,sizeof input,hash)==0;
    if(ok){
        memcpy(bac->mac,hash,16);
        for(unsigned i=0;i<16;i+=8){
            mbedtls_des_key_set_parity(bac->enc+i);
            mbedtls_des_key_set_parity(bac->mac+i);
        }
    }
    mbedtls_platform_zeroize(input,sizeof input);
    mbedtls_platform_zeroize(hash,sizeof hash);
    return ok;
}

static bool crypt(const Bac *bac,bool encrypt,const uint8_t *in,uint8_t *out,size_t size)
{
    mbedtls_des3_context ctx;
    uint8_t iv[8]={0};
    mbedtls_des3_init(&ctx);
    int rc=encrypt?mbedtls_des3_set2key_enc(&ctx,bac->enc):mbedtls_des3_set2key_dec(&ctx,bac->enc);
    if(!rc)rc=mbedtls_des3_crypt_cbc(&ctx,encrypt?MBEDTLS_DES_ENCRYPT:MBEDTLS_DES_DECRYPT,
                                   size,iv,in,out);
    mbedtls_des3_free(&ctx);
    return rc==0;
}

/* ISO 9797-1 algorithm 3, padding method 2. */
static bool retail_mac(const Bac *bac,const uint8_t *data,size_t size,uint8_t mac[8])
{
    mbedtls_des_context ctx;
    uint8_t iv[8]={0},block[8]={0};
    size_t full=size&~(size_t)7;
    mbedtls_des_init(&ctx);
    int rc=mbedtls_des_setkey_enc(&ctx,bac->mac);
    for(size_t i=0;!rc && i<full;i+=8)
        rc=mbedtls_des_crypt_cbc(&ctx,MBEDTLS_DES_ENCRYPT,8,iv,data+i,mac);
    memcpy(block,data+full,size-full);
    block[size-full]=0x80;
    if(!rc)rc=mbedtls_des_crypt_cbc(&ctx,MBEDTLS_DES_ENCRYPT,8,iv,block,mac);
    if(!rc)rc=mbedtls_des_setkey_dec(&ctx,bac->mac+8);
    if(!rc)rc=mbedtls_des_crypt_ecb(&ctx,iv,block);
    if(!rc)rc=mbedtls_des_setkey_enc(&ctx,bac->mac);
    if(!rc)rc=mbedtls_des_crypt_ecb(&ctx,block,mac);
    mbedtls_des_free(&ctx);
    mbedtls_platform_zeroize(block,sizeof block);
    return rc==0;
}

static bool transceive(const flipper_type4_io_t *io,const uint8_t *tx,size_t tx_size,
                       uint8_t *rx,size_t capacity,size_t *size)
{
    *size=0;
    if((io->stop && *io->stop) || !io->exchange(io->context,tx,tx_size,rx,capacity,size) ||
       *size<2 || *size>capacity || rx[*size-2]!=0x90 || rx[*size-1]!=0)return false;
    *size-=2;
    return true;
}

static bool authenticate(const flipper_type4_io_t *io,Bac *bac)
{
    uint8_t hash[20],send[32],received[32],tx[46]={0,0x82,0,0,40},rx[258],mac[8];
    size_t size;
    const uint8_t select[]={0,0xa4,4,0x0c,7,0xa0,0,0,2,0x47,0x10,1};
    const uint8_t challenge[]={0,0x84,0,0,8};
    bool ok=false;
    if(mbedtls_sha1(io->request->iso_bac_mrz,NFC_ISO_BAC_MRZ_SIZE,hash) ||
       !derive(bac,hash) || !transceive(io,select,sizeof select,rx,sizeof rx,&size) ||
       !transceive(io,challenge,sizeof challenge,rx,sizeof rx,&size) || size!=8)goto done;
    io->random(io->random_context,send,8);
    memcpy(send+8,rx,8);
    io->random(io->random_context,send+16,16);
    tx[45]=40;
    if(!crypt(bac,true,send,tx+5,32) || !retail_mac(bac,tx+5,32,tx+37) ||
       !transceive(io,tx,sizeof tx,rx,sizeof rx,&size) || size!=40 ||
       !retail_mac(bac,rx,32,mac) || !equal(mac,rx+32,8) ||
       !crypt(bac,false,rx,received,32) ||
       !equal(received,send+8,8) || !equal(received+8,send,8))goto done;
    for(unsigned i=0;i<16;i++)hash[i]=send[i+16]^received[i+16];
    memcpy(bac->ssc,received+4,4);
    memcpy(bac->ssc+4,received+12,4);
    ok=derive(bac,hash);
done:
    mbedtls_platform_zeroize(hash,sizeof hash);
    mbedtls_platform_zeroize(send,sizeof send);
    mbedtls_platform_zeroize(received,sizeof received);
    mbedtls_platform_zeroize(tx,sizeof tx);
    return ok;
}

static void advance(Bac *bac)
{
    for(unsigned i=8;i && !++bac->ssc[i-1];i--){}
}

static bool unwrap(Bac *bac,uint8_t *rx,size_t size,uint8_t *out,size_t expected)
{
    const uint8_t *at=rx,*encrypted=NULL,*value;
    size_t remaining=size,length,encrypted_size=0;
    unsigned tag;
    if(remaining && *at==0x87){
        if(!flipper_nfc_iso_tlv(&at,&remaining,&tag,&value,&length) ||
           length<9 || value[0]!=1 || (length-1)%8 || length>137)return false;
        encrypted=value+1;
        encrypted_size=length-1;
    }
    if(!flipper_nfc_iso_tlv(&at,&remaining,&tag,&value,&length) ||
       tag!=0x99 || length!=2 || value[0]!=0x90 || value[1]!=0)return false;
    size_t authenticated=(size_t)(at-rx);
    if(!flipper_nfc_iso_tlv(&at,&remaining,&tag,&value,&length) ||
       tag!=0x8e || length!=8 || remaining)return false;
    uint8_t input[150],mac[8],plain[136];
    if(authenticated>sizeof input-8)return false;
    memcpy(input,bac->ssc,8);
    memcpy(input+8,rx,authenticated);
    if(!retail_mac(bac,input,authenticated+8,mac) || !equal(mac,value,8))return false;
    if(!expected)return !encrypted;
    bool ok=false;
    if(encrypted && encrypted_size>expected && crypt(bac,false,encrypted,plain,encrypted_size)){
        size_t at_padding=encrypted_size;
        while(at_padding && !plain[at_padding-1])at_padding--;
        ok=at_padding==expected+1 && plain[expected]==0x80;
        if(ok)memcpy(out,plain,expected);
    }
    mbedtls_platform_zeroize(plain,sizeof plain);
    return ok;
}

static bool secure_command(const flipper_type4_io_t *io,Bac *bac,uint16_t offset,
                           uint8_t *out,uint8_t length)
{
    uint8_t tx[32]={0x0c,length?0xb0:0xa4,length?(uint8_t)(offset>>8):2,
                    length?(uint8_t)offset:0x0c};
    size_t objects;
    if(length){
        tx[5]=0x97;tx[6]=1;tx[7]=length;
        objects=3;
    }else{
        const uint8_t select[]={0x01,0x1e,0x80,0,0,0,0,0};
        tx[5]=0x87;tx[6]=9;tx[7]=1;
        if(!crypt(bac,true,select,tx+8,sizeof select))return false;
        objects=11;
    }
    uint8_t input[27]={0},rx[258];
    advance(bac);
    memcpy(input,bac->ssc,8);
    memcpy(input+8,tx,4);
    input[12]=0x80;
    memcpy(input+16,tx+5,objects);
    tx[4]=objects+10;
    tx[5+objects]=0x8e;tx[6+objects]=8;
    if(!retail_mac(bac,input,16+objects,tx+7+objects))return false;
    size_t size;
    if(!transceive(io,tx,16+objects,rx,sizeof rx,&size))return false;
    advance(bac);
    return unwrap(bac,rx,size,out,length);
}

bool flipper_bac_directory(const flipper_type4_io_t *io,uint8_t *data,size_t capacity,size_t *size)
{
    if(!io || !io->exchange || !io->request || !io->random || !data || capacity<4 || !size)return false;
    *size=0;
    Bac bac={0};
    bool ok=authenticate(io,&bac) && secure_command(io,&bac,0,NULL,0) &&
        secure_command(io,&bac,0,data,4) && data[0]==0x60;
    if(ok){
        size_t header=2,body=data[1];
        if(body==0x81){header=3;body=data[2];}
        else if(body==0x82){header=4;body=(size_t)data[2]<<8|data[3];}
        else if(body>=0x80)ok=false;
        size_t end=header+body;
        ok=ok && end>=4 && end<=capacity;
        for(size_t offset=4;ok && offset<end;){
            size_t take=end-offset;if(take>128)take=128;
            ok=secure_command(io,&bac,offset,data+offset,take);
            offset+=take;
        }
        if(ok)*size=end;
    }
    mbedtls_platform_zeroize(&bac,sizeof bac);
    return ok;
}
