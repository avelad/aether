#include "subghz_library.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static bool name_valid(const char* name, size_t cap) {
    if(!name || !*name || strlen(name)>=cap) return false;
    bool content=false;
    for(const unsigned char* p=(const unsigned char*)name; *p; p++) {
        if(*p<32 || *p==127) return false;
        if(*p!=' ') content=true;
    }
    return content;
}
bool sg_library_file_name_valid(const char* file) {
    return name_valid(file,SG_FILE_NAME) && strcmp(file,".") && strcmp(file,"..") &&
           !strpbrk(file,"/\\:*?\"<>|");
}
static sg_remote_t* remote(sg_library_t* l, uint32_t id) {
    for(size_t i=0;i<l->remote_count;i++) if(l->remotes[i].id==id) return &l->remotes[i];
    return NULL;
}
uint32_t sg_library_add_remote(sg_library_t* l, const char* name) {
    if(!l || l->remote_count==SG_REMOTES_MAX || !name_valid(name,SG_REMOTE_NAME)) return 0;
    uint32_t id=1;
    while(remote(l,id)) { if(++id==0) return 0; }
    sg_remote_t* r=&l->remotes[l->remote_count++];
    *r=(sg_remote_t){.id=id}; strcpy(r->name,name); return id;
}
bool sg_library_rename(sg_library_t* l, uint32_t id, const char* name) {
    sg_remote_t* r=l?remote(l,id):NULL;
    if(!r || !name_valid(name,SG_REMOTE_NAME)) return false;
    strcpy(r->name,name); return true;
}
bool sg_library_add_button(sg_library_t* l, uint32_t id, const char* name, const char* file) {
    if(!l || !remote(l,id) || l->button_count==SG_BUTTONS_MAX ||
       !name_valid(name,SG_BUTTON_NAME) || !sg_library_file_name_valid(file)) return false;
    for(size_t i=0;i<l->button_count;i++)
        if(l->buttons[i].remote==id && !strcmp(l->buttons[i].name,name)) return false;
    sg_button_t* b=&l->buttons[l->button_count++];
    *b=(sg_button_t){.remote=id}; strcpy(b->name,name); strcpy(b->file,file); return true;
}
bool sg_library_rename_button(sg_library_t* l, size_t index, const char* name) {
    if(!l || index>=l->button_count || !name_valid(name,SG_BUTTON_NAME)) return false;
    for(size_t i=0;i<l->button_count;i++)
        if(i!=index && l->buttons[i].remote==l->buttons[index].remote && !strcmp(l->buttons[i].name,name)) return false;
    strcpy(l->buttons[index].name,name); return true;
}
void sg_library_remove_button(sg_library_t* l, size_t index) {
    if(!l || index>=l->button_count) return;
    memmove(l->buttons+index,l->buttons+index+1,(l->button_count-index-1)*sizeof(l->buttons[0]));
    l->button_count--;
}
void sg_library_remove_remote(sg_library_t* l, uint32_t id) {
    if(!l) return;
    for(size_t i=l->button_count;i>0;i--) if(l->buttons[i-1].remote==id) sg_library_remove_button(l,i-1);
    for(size_t i=0;i<l->remote_count;i++) if(l->remotes[i].id==id) {
        memmove(l->remotes+i,l->remotes+i+1,(l->remote_count-i-1)*sizeof(l->remotes[0]));
        l->remote_count--; break;
    }
}
size_t sg_library_button_count(const sg_library_t* l, uint32_t id) {
    size_t n=0; if(l) for(size_t i=0;i<l->button_count;i++) if(l->buttons[i].remote==id) n++; return n;
}
bool sg_library_load(sg_library_t* out, const char* path) {
    if(!out || !path) return false;
    memset(out,0,sizeof(*out));
    FILE* f=fopen(path,"r");
    if(!f && errno==ENOENT) {
        char backup[192];
        if(snprintf(backup,sizeof(backup),"%s.bak",path)>=(int)sizeof(backup)) return false;
        f=fopen(backup,"r");
        if(!f) return errno==ENOENT;
    }
    if(!f) return false;
    sg_library_t* l=calloc(1,sizeof(*l)); if(!l) { fclose(f); return false; }
    char line[256]; bool ok=fgets(line,sizeof(line),f) && !strcmp(line,"Aether SubGHz Library\t1\n");
    while(ok && fgets(line,sizeof(line),f)) {
        size_t len=strlen(line);
        if(!len || line[len-1]!='\n') { ok=false; break; }
        line[len-1]=0;
        char* fields[4]={line}; size_t n=1;
        for(char* p=line; *p;p++) if(*p=='\t') {
            *p=0; if(n==4) { ok=false; break; } fields[n++]=p+1;
        }
        if(!ok || n!=4) { ok=false; break; }
        char* end; unsigned long id=strtoul(fields[1],&end,10);
        if(!id || id>UINT32_MAX || *end) { ok=false; break; }
        if(!strcmp(fields[0],"M")) {
            if(remote(l,(uint32_t)id) || l->remote_count==SG_REMOTES_MAX ||
               (strcmp(fields[2],"0") && strcmp(fields[2],"1")) ||
               !name_valid(fields[3],SG_REMOTE_NAME)) { ok=false; break; }
            sg_remote_t* r=&l->remotes[l->remote_count++];
            r->id=(uint32_t)id; r->favorite=*fields[2]=='1'; strcpy(r->name,fields[3]);
        } else if(!strcmp(fields[0],"B")) {
            ok=sg_library_add_button(l,(uint32_t)id,fields[2],fields[3]);
        } else ok=false;
    }
    if(ferror(f)) ok=false;
    fclose(f); if(ok) *out=*l; free(l); return ok;
}
bool sg_library_save(const sg_library_t* l, const char* path) {
    if(!l || !path || l->remote_count>SG_REMOTES_MAX || l->button_count>SG_BUTTONS_MAX) return false;
    char temp[192]; if(snprintf(temp,sizeof(temp),"%s.tmp",path)>=(int)sizeof(temp)) return false;
    FILE* f=fopen(temp,"w"); if(!f) return false;
    bool ok=fputs("Aether SubGHz Library\t1\n",f)>=0;
    for(size_t i=0;ok && i<l->remote_count;i++) {
        const sg_remote_t* r=&l->remotes[i];
        ok=r->id && name_valid(r->name,SG_REMOTE_NAME) &&
           fprintf(f,"M\t%u\t%u\t%s\n",(unsigned)r->id,r->favorite?1:0,r->name)>0;
    }
    for(size_t i=0;ok && i<l->button_count;i++) {
        const sg_button_t* b=&l->buttons[i];
        ok=name_valid(b->name,SG_BUTTON_NAME) && sg_library_file_name_valid(b->file) &&
           fprintf(f,"B\t%u\t%s\t%s\n",(unsigned)b->remote,b->name,b->file)>0;
    }
    if(fclose(f)!=0) ok=false;
    if(ok && rename(temp,path)!=0) {
        /* FAT's f_rename cannot replace an existing destination. Keep the
         * previous complete index until the new one has its final name. A
         * power cut between these renames is recovered from .bak on load. */
        char backup[192];
        if(snprintf(backup,sizeof(backup),"%s.bak",path)>=(int)sizeof(backup)) ok=false;
        else {
            struct stat st;
            ok=stat(path,&st)==0;
            if(ok) { remove(backup); ok=rename(path,backup)==0; }
            if(ok && rename(temp,path)!=0) { rename(backup,path); ok=false; }
            if(ok) remove(backup);
        }
    }
    if(!ok) remove(temp);
    return ok;
}
