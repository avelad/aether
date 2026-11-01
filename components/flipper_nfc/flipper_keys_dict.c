/* Streaming Flipper dictionaries, with the embedded system dictionary as the
 * fallback for the nested poller's standard asset path. */
#include "toolbox/keys_dict.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

extern const uint8_t mfc_dict_start[] asm("_binary_mf_classic_dict_nfc_start") __attribute__((weak));
extern const uint8_t mfc_dict_end[] asm("_binary_mf_classic_dict_nfc_end") __attribute__((weak));
struct KeysDict {FILE *file;const uint8_t *start,*cursor,*end;size_t key_size,total;};
static bool system_path(const char *path){return strstr(path,"/mf_classic_dict_nested.nfc")!=NULL;}
static bool user_path(const char *path){return strstr(path,"/mf_classic_dict_user_nested.nfc")!=NULL;}
static int nibble(unsigned char c){if(c>='0'&&c<='9')return c-'0';c=tolower(c);return c>='a'&&c<='f'?c-'a'+10:-1;}
static bool parse(const char *line,uint8_t key[6]){
    const unsigned char *p=(const unsigned char *)line;
    while(isspace(*p))p++;
    if(!*p || *p=='#')return false;
    for(unsigned i=0;i<6;i++){
        while(isspace(*p))p++;
        int hi=nibble(*p);if(hi<0 || !p[1])return false;
        int lo=nibble(p[1]);if(lo<0)return false;key[i]=(hi<<4)|lo;p+=2;
    }
    while(isspace(*p))p++;
    return !*p || *p=='#';
}
static bool line(KeysDict *d,char out[128]){
    if(d->file){
        if(!fgets(out,128,d->file))return false;
        if(!strchr(out,'\n') && !feof(d->file)){
            int c;while((c=fgetc(d->file))!=EOF && c!='\n'){}out[0]='#';out[1]=0;
        }
        return true;
    }
    if(d->cursor>=d->end)return false;
    size_t n=0;bool long_line=false;
    while(d->cursor<d->end && *d->cursor!='\n'){
        if(n<127)out[n++]=*d->cursor;else long_line=true;d->cursor++;
    }
    if(d->cursor<d->end)d->cursor++;
    out[n]=0;if(long_line){out[0]='#';out[1]=0;}return true;
}
bool keys_dict_check_presence(const char *path){
    if(!path)return false;
    FILE *f=fopen(path,"r");if(!f && user_path(path))f=fopen("/sdcard/nfc/keys.txt","r");
    if(f){fclose(f);return true;}
    return system_path(path) && mfc_dict_start && mfc_dict_end && (uintptr_t)mfc_dict_end>(uintptr_t)mfc_dict_start;
}
KeysDict *keys_dict_alloc(const char *path,KeysDictMode mode,size_t key_size){
    if(!path || key_size!=6)return NULL;
    KeysDict *d=calloc(1,sizeof *d);if(!d)return NULL;d->key_size=key_size;
    d->file=fopen(path,mode==KeysDictModeOpenAlways?"a+":"r");
    if(!d->file && user_path(path))d->file=fopen("/sdcard/nfc/keys.txt",mode==KeysDictModeOpenAlways?"a+":"r");
    if(!d->file && system_path(path) && mfc_dict_start && mfc_dict_end && (uintptr_t)mfc_dict_end>(uintptr_t)mfc_dict_start){
        d->start=d->cursor=mfc_dict_start;d->end=mfc_dict_end;
    }
    if(!d->file && !d->start){free(d);return NULL;}
    keys_dict_rewind(d);
    uint8_t key[6];while(keys_dict_get_next_key(d,key,6))d->total++;keys_dict_rewind(d);return d;
}
void keys_dict_free(KeysDict *d){if(d){if(d->file)fclose(d->file);free(d);}}
void keys_dict_rewind(KeysDict *d){if(!d)return;if(d->file)rewind(d->file);else d->cursor=d->start;}
bool keys_dict_get_next_key(KeysDict *d,uint8_t *key,size_t size){
    if(!d || !key || size!=d->key_size)return false;
    char buffer[128];
    while(line(d,buffer))if(parse(buffer,key))return true;
    return false;
}
size_t keys_dict_get_total_keys(KeysDict *d){return d?d->total:0;}
