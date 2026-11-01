#include "flipper_nfc_type4.h"
#include <furi.h>
#include "flipper_nfc_isodep.h"
#include "flipper_nfc_port.h"
#include <furi_hal_nfc.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_poller_i.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct {
    const volatile bool *stop;
    volatile unsigned *progress;
    board_nfc_tag_t *tag;
    uint8_t *document;
    size_t capacity,*size;
    FuriThreadId caller;
    Iso14443_4aPoller *poller;
    BitBuffer *tx,*rx;
    bool ok;
} Context;
static bool frame(void *context,const uint8_t *tx,size_t size,uint8_t *rx,size_t cap,size_t *got,uint32_t wait){
    Context *c=context;bit_buffer_copy_bytes(c->tx,tx,size);bit_buffer_reset(c->rx);
    if(iso14443_3a_poller_send_standard_frame(c->poller->iso14443_3a_poller,c->tx,c->rx,wait)!=Iso14443_3aErrorNone)return false;
    *got=bit_buffer_get_size_bytes(c->rx);if(*got>cap)return false;
    memcpy(rx,bit_buffer_get_data(c->rx),*got);return true;
}
static NfcCommand callback(NfcGenericEvent event,void *context){
    Context *c=context;Iso14443_4aPollerEvent *e=event.event_data;
    if(c->stop && *c->stop){furi_thread_flags_set(c->caller,1);return NfcCommandStop;}
    if(e->type==Iso14443_4aPollerEventTypeError)return NfcCommandContinue;
    c->poller=event.instance;
    const Iso14443_4aData *data=iso14443_4a_poller_get_data(c->poller);
    flipper_isodep_t session={.frame=frame,.context=c,.stop=c->stop,.fwt_fc=iso14443_4a_get_fwt_fc_max(data)};
    flipper_type4_io_t io={.exchange=flipper_isodep_exchange,.context=&session,.stop=c->stop,.progress=c->progress};
    c->ok=flipper_type4_read(&io,data,c->tag,c->document,c->capacity,c->size);
    furi_thread_flags_set(c->caller,1);return NfcCommandStop;
}
bool flipper_nfc_type4_run(const volatile bool *stop,volatile unsigned *progress,
                          board_nfc_tag_t *tag,uint8_t *document,size_t cap,size_t *size){
    if(furi_hal_nfc_init()!=FuriHalNfcErrorNone){flipper_nfc_hal_deinit();return false;}
    Context c={.stop=stop,.progress=progress,.tag=tag,.document=document,.capacity=cap,.size=size,
        .caller=furi_thread_get_current_id(),.tx=bit_buffer_alloc(260),.rx=bit_buffer_alloc(260)};
    Nfc *nfc=nfc_alloc();NfcPoller *poller=nfc_poller_alloc(nfc,NfcProtocolIso14443_4a);
    furi_thread_flags_clear(1);nfc_poller_start(poller,callback,&c);
    for(unsigned waited=0;waited<60000;waited+=100){
        if(furi_thread_flags_wait(1,FuriFlagWaitAny,100)==1 || (stop && *stop))break;
    }
    nfc_poller_stop(poller);nfc_poller_free(poller);nfc_free(nfc);
    bit_buffer_free(c.tx);bit_buffer_free(c.rx);flipper_nfc_hal_deinit();
    return c.ok && !(stop && *stop);
}
