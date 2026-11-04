/* Bounded native Ultralight poller. Adapt state boundaries here, rather than
 * changing the vendored state machine: public reads never guess a password,
 * secret pages count only after authentication, and restores verify each user
 * page without writing configuration, OTP, keys, locks or session registers. */
#include "flipper_nfc_ultralight.h"
#include "flipper_nfc_port.h"
#include "nfc_memory.h"
#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_nfc.h>
#include <nfc/nfc.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight_poller_i.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight_poller_defs.h>
#include <string.h>

typedef struct {
    const board_nfc_tag_t *expected,*source;
    const uint8_t *key,*source_dump;size_t key_size,source_size;
    const volatile bool *stop;volatile unsigned *percent;
    board_nfc_tag_t *tag;uint8_t *dump;size_t capacity,*size;
    Iso14443_3aData identity;bool pinned,ok;
    MfUltralightPoller *ul;FuriThreadId caller;
    board_nfc_wr_state_t result;
} Session;
static bool stopped(Session *s){return *s->stop;}
static bool same(const Iso14443_3aData *a,const Iso14443_3aData *b) {
    return a->uid_len==b->uid_len && !memcmp(a->uid,b->uid,a->uid_len);
}
static void finish(Session *s){furi_thread_flags_set(s->caller,1);}
static bool authenticate(Session *s) {
    MfUltralightPoller *p=s->ul;
    if(!s->key_size)return true;
    if(p->data->type!=MfUltralightTypeMfulC) {
        if(s->key_size!=4 || !mf_ultralight_support_feature(p->feature_set,MfUltralightFeatureSupportPasswordAuth))return false;
        memcpy(p->auth_context.password.data,s->key,4);
        return mf_ultralight_poller_auth_pwd(p,&p->auth_context)==MfUltralightErrorNone;
    }
    if(s->key_size!=16)return false;
    memcpy(p->auth_context.tdes_key.data,s->key,16);
    uint8_t rnd[8],out[16],reply[8];furi_hal_random_fill_buf(rnd,sizeof rnd);
    if(mf_ultralight_poller_authenticate_start(p,rnd,out)!=MfUltralightErrorNone ||
       mf_ultralight_poller_authenticate_end(p,out+8,out,reply)!=MfUltralightErrorNone)return false;
    mf_ultralight_3des_shift_data(rnd);return !memcmp(rnd,reply,8);
}
static board_nfc_wr_state_t restore(Session *s) {
    MfUltralightPoller *p=s->ul;uint8_t type;
    if(!nfc_ul_model(s->source->ultralight_identified,s->source->ultralight_type,s->source->version,&type) ||
       p->data->type!=type || memcmp(&p->data->version,s->source->version,8))return BOARD_NFC_WR_MISMATCH;
    if(!authenticate(s))return BOARD_NFC_WR_LOCKED;
    unsigned total=0,verified=0;
    for(unsigned page=0;page<nfc_ul_pages(type);page++)if(nfc_ul_user_page(type,page))total++;
    for(unsigned page=0;page<nfc_ul_pages(type);page++) {
        if(!nfc_ul_user_page(type,page))continue;
        if(stopped(s))return verified?BOARD_NFC_WR_PARTIAL:BOARD_NFC_WR_ERROR;
        uint8_t wire=(uint8_t)page;MfUltralightPageReadCommandData read;
        if(MF_ULTRALIGHT_IS_NTAG_I2C(type)) {
            uint8_t sector,left;
            if(!mf_ultralight_poller_ntag_i2c_addr_lin_to_tag(p,page,&sector,&wire,&left) ||
               mf_ultralight_poller_read_page_from_sector(p,sector,wire,&read)!=MfUltralightErrorNone)
                return verified?BOARD_NFC_WR_PARTIAL:BOARD_NFC_WR_LOCKED;
        }
        MfUltralightPage data;memcpy(data.data,s->source_dump+page*4,4);
        if(mf_ultralight_poller_write_page(p,wire,&data)!=MfUltralightErrorNone ||
           mf_ultralight_poller_read_page(p,wire,&read)!=MfUltralightErrorNone ||
           memcmp(read.page[0].data,data.data,4))return BOARD_NFC_WR_PARTIAL;
        verified++;if(s->percent)*s->percent=verified*100/total;
    }
    return BOARD_NFC_WR_DONE;
}
static NfcCommand callback(NfcGenericEvent event,void *context) {
    Session *s=context;MfUltralightPollerEvent *e=event.event_data;MfUltralightPoller *p=s->ul;
    if(stopped(s)){finish(s);return NfcCommandStop;}
    if(e->type==MfUltralightPollerEventTypeRequestMode)e->data->poller_mode=MfUltralightPollerModeRead;
    else if(e->type==MfUltralightPollerEventTypeAuthRequest) {
        memset(e->data,0,sizeof *e->data);e->data->auth_context.skip_auth=!s->key_size;
        if(s->key_size) {
            if(p->data->type==MfUltralightTypeMfulC && s->key_size==16)
                memcpy(e->data->auth_context.tdes_key.data,s->key,16);
            else if(p->data->type!=MfUltralightTypeMfulC && s->key_size==4)
                memcpy(e->data->auth_context.password.data,s->key,4);
            else {finish(s);return NfcCommandStop;}
        }
    } else if(e->type==MfUltralightPollerEventTypeAuthFailed || e->type==MfUltralightPollerEventTypeReadFailed) {
        finish(s);return NfcCommandStop;
    } else if(e->type==MfUltralightPollerEventTypeReadSuccess) {
        if(s->source){s->result=restore(s);s->ok=s->result==BOARD_NFC_WR_DONE;}
        else if(p->data->pages_read && p->data->pages_read*4u<=s->capacity) {
            const MfUltralightData *m=p->data;board_nfc_tag_t *t=s->tag;memset(t,0,sizeof *t);
            t->kind=BOARD_NFC_A;t->type=BOARD_NFC_T_ULTRALIGHT;t->uid_len=s->identity.uid_len;
            memcpy(t->uid,s->identity.uid,t->uid_len);t->atqa=s->identity.atqa[0]|(uint16_t)s->identity.atqa[1]<<8;t->sak=s->identity.sak;
            t->ultralight_identified=true;t->ultralight_type=m->type;t->blocks=m->pages_total;t->block_size=4;
            memcpy(t->version,&m->version,8);memcpy(t->signature,m->signature.data,32);
            for(unsigned i=0;i<3;i++){t->counters[i]=m->counter[i].counter;t->tearing[i]=m->tearing_flag[i].data;}
            t->auth_attempts=m->auth_attempts;*s->size=m->pages_read*4u;
            memcpy(s->dump,m->page,*s->size);s->ok=true;
        }
        finish(s);return NfcCommandStop;
    }
    return NfcCommandContinue;
}
static NfcCommand parent_callback(NfcGenericEvent event,void *context) {
    Session *s=context;MfUltralightPoller *p=s->ul;Iso14443_3aPollerEvent *e=event.event_data;
    if(stopped(s)){finish(s);return NfcCommandStop;}
    if(e->type!=Iso14443_3aPollerEventTypeReady)return NfcCommandContinue;
    if(!p){s->ul=p=mf_ultralight_poller_alloc(event.instance);mf_ultralight_poller.set_callback(p,callback,s);}
    const Iso14443_3aData *iso=iso14443_3a_poller_get_data(event.instance);
    if(!s->pinned) {
        if(iso->uid_len!=7 || iso->sak || (s->expected &&
           (s->expected->uid_len!=iso->uid_len || memcmp(s->expected->uid,iso->uid,iso->uid_len)))) {
            finish(s);return NfcCommandStop;
        }
        s->identity=*iso;s->pinned=true;
    } else if(!same(&s->identity,iso)){finish(s);return NfcCommandStop;}
    if(p->state==MfUltralightPollerStateGetFeatureSet) {
        const uint8_t zero[8]={0};uint8_t type;
        if((p->data->type>=MfUltralightTypeUL11 || memcmp(&p->data->version,zero,8)) &&
           (!nfc_ul_version_type((const uint8_t *)&p->data->version,&type) || type!=p->data->type)) {
            finish(s);return NfcCommandStop;
        }
    }
    /* The upstream C AuthRequest union overlaps key_provided and tdes_key.
     * Authenticate explicitly to keep all sixteen supplied bytes intact. */
    if(p->state==MfUltralightPollerStateAuthMfulC) {
        if(s->key_size) {
            p->auth_context.auth_success=authenticate(s);
            if(!p->auth_context.auth_success){finish(s);return NfcCommandStop;}
        }
        p->state=MfUltralightPollerStateReadPages;
    }
    if(p->state==MfUltralightPollerStateReadPages && s->key_size && !p->auth_context.auth_success) {
        finish(s);return NfcCommandStop;
    }
    /* The native finalizer can mark all C pages present after an early RF
     * failure. Only pages 0..43 plus a verified key establish a complete C. */
    if(p->state==MfUltralightPollerStateCheckMfulCAuthStatus && p->pages_read<44)
        p->state=MfUltralightPollerStateReadSuccess;
    if(p->state==MfUltralightPollerStateTryDefaultPass) {
        MfUltralightConfigPages *config=NULL;
        if(mf_ultralight_support_feature(p->feature_set,MfUltralightFeatureSupportPasswordAuth) &&
           mf_ultralight_get_config_page(p->data,&config) && config) {
            if(p->auth_context.auth_success){config->password=p->auth_context.password;config->pack=p->auth_context.pack;}
            else {unsigned secret=mf_ultralight_get_config_page_num(p->data->type)+2u;
                if(p->pages_read>secret){p->pages_read=secret;p->data->pages_read=secret;}}
        }
        p->state=MfUltralightPollerStateReadSuccess;
    }
    if(s->percent && !s->source && p->pages_total)*s->percent=p->pages_read*100/p->pages_total;
    return mf_ultralight_poller.run(event,p);
}
static bool run(Session *s) {
    if(!s->stop || *s->stop || (s->key_size!=0 && s->key_size!=4 && s->key_size!=16) ||
       (s->key_size && !s->key))return false;
    if(furi_hal_nfc_init()!=FuriHalNfcErrorNone){flipper_nfc_hal_deinit();return false;}
    Nfc *nfc=nfc_alloc();NfcPoller *parent=nfc_poller_alloc(nfc,NfcProtocolIso14443_3a);
    s->caller=furi_thread_get_current_id();furi_thread_flags_clear(1);
    nfc_poller_start(parent,parent_callback,s);
    for(unsigned waited=0;!*s->stop && waited<120000;waited+=100)
        if(furi_thread_flags_wait(1,FuriFlagWaitAny,100)==1)break;
    nfc_poller_stop(parent);if(s->ul)mf_ultralight_poller_free(s->ul);nfc_poller_free(parent);nfc_free(nfc);
    flipper_nfc_hal_deinit();return s->ok && !*s->stop;
}
bool flipper_ultralight_run(const board_nfc_tag_t *expected,const uint8_t *key,size_t key_size,
    const volatile bool *stop,volatile unsigned *percent,board_nfc_tag_t *tag,
    uint8_t *dump,size_t capacity,size_t *size) {
    if(!tag || !dump || !size)return false;
    *size=0;Session s={.expected=expected,.key=key,.key_size=key_size,.stop=stop,.percent=percent,
        .tag=tag,.dump=dump,.capacity=capacity,.size=size};return run(&s);
}
board_nfc_wr_state_t flipper_ultralight_restore(const board_nfc_tag_t *source,const uint8_t *dump,
    size_t size,const uint8_t *key,size_t key_size,const volatile bool *stop,volatile unsigned *percent) {
    uint8_t type;
    if(!source || !dump || !nfc_ul_model(source->ultralight_identified,source->ultralight_type,source->version,&type) ||
       source->blocks!=nfc_ul_pages(type) || !nfc_ul_user_complete(type,size))return BOARD_NFC_WR_ERROR;
    Session s={.source=source,.source_dump=dump,.source_size=size,.key=key,.key_size=key_size,
        .stop=stop,.percent=percent,.result=BOARD_NFC_WR_ERROR};run(&s);return s.result;
}
